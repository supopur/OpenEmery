#include "debug_hud.hpp"
#include "fire_demo.hpp"
#include "panels.hpp"
#include "scene.hpp"
#include "sim_view.hpp"

#include "oe/drivers/renderer.hpp"
#include "oe/render/fire.hpp"
#include "oe/render/graphics_settings.hpp"
#include "oe/render/shadows.hpp"
#include "oe/render/water.hpp"

#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <string>

namespace oe::viewer {
namespace {

constexpr float kRadToDeg = 180.0f / std::numbers::pi_v<float>;
constexpr float kDegToRad = std::numbers::pi_v<float> / 180.0f;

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

// What only had a command line flag or a key.
void draw_display_section(DebugContext& ctx) {
    if (!ImGui::CollapsingHeader("Display & animation", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    if (ctx.config) {
        if (ImGui::Checkbox("VSync", &ctx.config->vsync)) {
            ctx.gpu.set_vsync(ctx.config->vsync);
        }
        ImGui::Checkbox("Wait for the GPU", &ctx.config->wait_for_gpu);
        help_marker("As --gpu-wait: \"GPU wait\" in View/Frame is then the GPU's time for the scene.");
    }
    if (ctx.game_hud) {
        ImGui::Checkbox("Game interface", ctx.game_hud);
    }
    if (ctx.debug_buttons) {
        ImGui::Checkbox("UI button bounds", ctx.debug_buttons);
        help_marker("Outline enabled buttons in purple. Hover a button to highlight its hit area.");
    }
    if (ctx.paused) {
        ImGui::Checkbox("Pause animation (Space)", ctx.paused);
    }
    const std::string clip = ctx.scene.clip_label();
    if (!clip.empty()) {
        int step = 0;
        if (ImGui::ArrowButton("##previous_clip", ImGuiDir_Left)) {
            step = -1;
        }
        ImGui::SameLine();
        if (ImGui::ArrowButton("##next_clip", ImGuiDir_Right)) {
            step = 1;
        }
        ImGui::SameLine();
        ImGui::TextUnformatted(clip.c_str());
        if (step != 0) {
            ctx.scene.next_clip(step);
            if (ctx.clip_time_ms) {
                *ctx.clip_time_ms = 0;
            }
        }
    }
}

void draw_detail_panel(DebugContext& ctx) {
    auto& d = ctx.gpu.detail_debug;
    const auto& stats = ctx.gpu.stats();
    ImGui::Text("%.1f FPS   %.2f ms   %u draws", ImGui::GetIO().Framerate, ctx.frame_ms, stats.draws);
    ImGui::Text("%.2f M triangles   %.2f M shadow", static_cast<double>(stats.triangles) / 1e6,
                static_cast<double>(stats.shadow_triangles) / 1e6);
    if (ctx.config) {
        ImGui::Text("MSAA %ux   VSync %s", ctx.gpu.msaa_samples(), ctx.config->vsync ? "on" : "off");
        help_marker("1x means MSAA is off. Change MSAA in View / Graphics. "
                    "VSync can limit the frame rate to the display refresh rate.");
    }
    ImGui::PushItemWidth(180);
    ImGui::SeparatorText("Mesh detail");
    ImGui::Combo("Mesh LOD", &d.mesh,
                 "Automatic\0Full (0)\0Finest (1)\0Fine (2)\0Medium (3)\0Coarse (4)\0Tiny (5)\0");
    help_marker("Forces all eligible models. Missing levels fall back to finer geometry. "
                "Terrain and animated vertex buffers stay full.");
    ImGui::BeginDisabled(d.mesh != 0);
    if (ImGui::SliderFloat("Coarse up to", &d.lod.coarse_px, 0, 256, "%.0f px", ImGuiSliderFlags_AlwaysClamp)) {
        d.lod.medium_px = std::max(d.lod.medium_px, d.lod.coarse_px);
    }
    help_marker("Diameter of each instance in native scene pixels. Tiny starts at half of this.");
    if (ImGui::SliderFloat("Medium up to", &d.lod.medium_px, 0, 512, "%.0f px", ImGuiSliderFlags_AlwaysClamp)) {
        d.lod.coarse_px = std::min(d.lod.coarse_px, d.lod.medium_px);
    }
    help_marker("Fine reaches to twice this, finest to four times. Set both limits and \"Cards up to\" to zero for full detail.");
    ImGui::SliderFloat("Skip below", &d.lod.cull_px, 0, 32, "%.1f px", ImGuiSliderFlags_AlwaysClamp);
    help_marker("Objects smaller than this are not drawn. People always are.");
    ImGui::SliderFloat("Cards up to", &d.lod.card_px, 0, 64, "%.0f px", ImGuiSliderFlags_AlwaysClamp);
    help_marker("Objects up to this size are drawn as flat pictures of themselves.");
    ImGui::EndDisabled();
    ImGui::Checkbox("Tint by mesh LOD", &d.tint);
    const auto& n = stats.lod_instances;
    ImGui::Text("By level: %u / %u / %u / %u / %u / %u / %u, cards %u", n[0], n[1], n[2], n[3], n[4], n[5], n[6],
                n[render::kCardLevel]);
    help_marker("Visible instance counts by actual mesh level, full detail first. The tint keeps textures "
                "and cutouts.");
    ImGui::Checkbox("Use LOD for dynamic shadows", &d.shadow_lod);
    help_marker("Off draws full geometry for moving shadows. Cached static shadows always use full detail.");

    ImGui::SeparatorText("Material mipmaps");
    auto& s = d.sampling;
    bool fixed = s.mip >= 0;
    if (ImGui::Checkbox("Force mip level", &fixed)) {
        s.mip = fixed ? 0 : -1;
    }
    help_marker("0 is the sharpest resident mip. Larger numbers are blurrier. Each texture clamps "
                "to its available levels. Sampling only, no change to streaming or the HUD.");
    if (fixed) {
        ImGui::SliderInt("Level", &s.mip, 0, 14, "%d", ImGuiSliderFlags_AlwaysClamp);
    } else {
        ImGui::SliderFloat("Mip bias", &s.bias, -4, 4, "%+.2f", ImGuiSliderFlags_AlwaysClamp);
        help_marker("Negative sharpens and can shimmer. Positive blurs. SDL ignores bias on Metal.");
    }
    ImGui::SliderInt("Anisotropy", &s.anisotropy, 1, 16, "%dx", ImGuiSliderFlags_AlwaysClamp);
    help_marker("Sharpens oblique surfaces such as roads. 1x disables anisotropic filtering.");
    ImGui::Checkbox("Blend between mip levels", &s.linear_mips);
    ImGui::Text("Streamed textures: %.1f MiB", static_cast<double>(stats.streamed_bytes) / 1048576);
    if (stats.sampler_failed) {
        ImGui::TextColored({1, 0.5f, 0.3f, 1}, "Sampler unavailable. Using defaults.");
    }

    ImGui::Text("%u x %u native   %.0f distance", stats.scene_width, stats.scene_height,
                ctx.scene.camera.distance);
    ImGui::PopItemWidth();
    ImGui::Separator();
    if (ImGui::Button("Reset detail settings")) {
        d = {};
        if (ctx.graphics) d.lod = ctx.graphics->mesh_detail;
    }
    ImGui::SameLine();
    ImGui::TextDisabled("This session only");
}

void draw_render_panel(DebugContext& ctx) {
    Scene& scene = ctx.scene;
    draw_display_section(ctx);

    if (ImGui::CollapsingHeader("Passes & Quality", ImGuiTreeNodeFlags_DefaultOpen)) {
        const char* quality_items[] = {"Off", "Low", "High"};

        // These three are fields of the graphics settings (View/Graphics shows them all); main
        // applies the settings to the scene, so there is one code path for flag, panel and file.
        render::GraphicsSettings* graphics = ctx.graphics;
        if (graphics) {
            int shadow_q = static_cast<int>(graphics->shadows.sun);
            if (ImGui::Combo("Shadows", &shadow_q, quality_items, 3)) {
                graphics->shadows.sun = static_cast<render::ShadowQuality>(shadow_q);
            }
        }

        ImGui::Checkbox("Shadow debug view", &scene.shadow_debug);
        help_marker("Shows shadow clipmap levels and cache tiles (red: rendered recently).");

        if (graphics) {
            int water_q = static_cast<int>(graphics->water.quality);
            if (ImGui::Combo("Water", &water_q, quality_items, 3)) {
                graphics->water.quality = static_cast<render::WaterQuality>(water_q);
            }
        }

        ImGui::Checkbox("Overlays / decals", &scene.overlays);
        help_marker("Draw map decals and detail polygons (AlphaMode::Blend).");

        if (graphics) {
            int fire_q = static_cast<int>(graphics->fire.quality);
            if (ImGui::Combo("Fire effects", &fire_q, quality_items, 3)) {
                graphics->fire.quality = static_cast<render::FireQuality>(fire_q);
            }
        }

        bool prepass = ctx.gpu.depth_prepass();
        if (ImGui::Checkbox("Depth pre-pass", &prepass)) {
            ctx.gpu.set_depth_prepass(prepass);
        }
        help_marker("Render opaque depth first so lighting and shadow sampling run once per pixel.");
    }

    if (ImGui::CollapsingHeader("Sun & Time of Day", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (ImGui::SliderFloat("Sun azimuth", &scene.sun_azimuth, 0.0f, 360.0f, "%.1f deg")) {
            scene.sun_azimuth = std::fmod(scene.sun_azimuth + 360.0f, 360.0f);
        }
        help_marker("Counter-clockwise angle from +X (east) in degrees.");

        ImGui::SliderFloat("Sun elevation", &scene.sun_elevation, 3.0f, 90.0f, "%.1f deg");
        help_marker("Degrees above the horizon (clamped to 3..90).");

        ImGui::SliderFloat("Sun speed", &scene.sun_speed, 0.0f, 30.0f, "%.1f deg/s");

        if (scene.time_gradient) {
            ImGui::Checkbox("Daylight gradient", &scene.daylight_enabled);
            help_marker("Light the map by its time-of-day gradient instead of the plain sun.");

            const double total_s = std::clamp(scene.day_seconds, 0.0, 86400.0);
            const int hh = static_cast<int>(total_s / 3600.0) % 24;
            const int mm = static_cast<int>(total_s / 60.0) % 60;
            const char* phase = scene.night() ? "Night" : "Day";

            if (ctx.sim.running()) {
                ImGui::Text("Time of day: %02d:%02d (%s)", hh, mm, phase);
                ImGui::SameLine();
                ImGui::TextDisabled("(set in Sim/Sim)");
            } else {
                float minutes = static_cast<float>(total_s / 60.0);
                char fmt[32];
                std::snprintf(fmt, sizeof(fmt), "%02d:%02d (%s)", hh, mm, phase);
                if (ImGui::SliderFloat("Time of day", &minutes, 0.0f, 1439.0f, fmt)) {
                    set_time_of_day(ctx, static_cast<double>(minutes) * 60.0);
                }
            }
        } else {
            ImGui::TextDisabled("Time of day: no time gradient loaded");
        }
    }

    if (ImGui::CollapsingHeader("Lighting & Atmosphere")) {
        ImGui::SliderFloat("Exposure", &scene.lighting.exposure, 0.1f, 5.0f, "%.2f");
        help_marker("HDR tone-mapping exposure multiplier.");

        bool fog_on = scene.lighting.fog_start < 1e20f;
        if (ImGui::Checkbox("Distance fog", &fog_on)) {
            if (fog_on) {
                scene.lighting.fog_start = 30000.0f;
                scene.lighting.fog_end = 80000.0f;
            } else {
                scene.lighting.fog_start = 1e30f;
                scene.lighting.fog_end = 1e31f;
            }
        }
        if (fog_on) {
            ImGui::DragFloat("Fog start", &scene.lighting.fog_start, 200.0f, 0.0f, 200000.0f, "%.0f");
            ImGui::DragFloat("Fog end", &scene.lighting.fog_end, 200.0f, scene.lighting.fog_start + 1.0f,
                             250000.0f, "%.0f");
        }

        const bool daylight_overriding = scene.daylight_enabled && scene.time_gradient.has_value();
        if (daylight_overriding) {
            ImGui::TextDisabled("Ambient, sky & sun color driven by daylight gradient.");
        }
        ImGui::ColorEdit3("Sun color", &scene.lighting.lights[0].color.x, ImGuiColorEditFlags_Float);
        ImGui::ColorEdit3("Sky ambient", &scene.lighting.sky_ambient.x, ImGuiColorEditFlags_Float);
        ImGui::ColorEdit3("Ground ambient", &scene.lighting.ground_ambient.x, ImGuiColorEditFlags_Float);
        ImGui::ColorEdit3("Background / fog", &scene.lighting.background.x, ImGuiColorEditFlags_Float);
    }

    if (ImGui::CollapsingHeader("Instances & Shadows", ImGuiTreeNodeFlags_DefaultOpen)) {
        const std::size_t total = scene.instances.size();
        const std::size_t dynamic = scene.instances.dynamic_count();
        const std::size_t statics = total - dynamic;
        const drivers::FrameStats& gs = ctx.gpu.stats();

        ImGui::Text("Scene instances: %zu (%zu static, %zu dynamic)", total, statics, dynamic);
        ImGui::Text("Visible (culled): %u  |  Draws: %u (prepass %u, overlay %u, water %u)", gs.instances,
                    gs.draws, gs.prepass_draws, gs.overlay_draws, gs.water_draws);

        const render::ShadowFrame& sf = scene.last_shadow_frame();
        if (scene.shadows.quality() == render::ShadowQuality::Off) {
            ImGui::TextDisabled("Shadows: Off");
        } else {
            const auto& st = sf.stats;
            const auto& cfg = scene.shadows.config();
            ImGui::Text("Shadow map: %ux%u x %u levels (first %u)", cfg.resolution, cfg.resolution,
                        cfg.levels, scene.shadows.first_level());
            ImGui::Text("Cache: %u tiles (%u renders), %u casters, %u missing", st.cache_tiles,
                        st.cache_renders, st.cache_casters, st.missing_tiles);
            ImGui::Text("Dynamic: %u levels, %u casters  |  Draws: %u (%u passes)", st.dynamic_levels,
                        st.dynamic_casters, gs.shadow_draws, gs.shadow_passes);
            if (st.rebaking || st.fading) {
                ImGui::Text("Status:%s%s", st.rebaking ? " rebaking" : "", st.fading ? " fading" : "");
            }
        }
    }
}

void draw_camera_panel(DebugContext& ctx) {
    Scene& scene = ctx.scene;
    render::Camera& cam = scene.camera;

    ImGui::DragFloat3("Target", &cam.pivot.x, 10.0f, -1e6f, 1e6f, "%.1f");

    if (scene.terrain && ImGui::Button("Focus ground")) {
        scene.focus_ground(cam.pivot.x, cam.pivot.y);
    }
    const Vec3 eye = cam.eye();
    ImGui::Text("Eye: (%.1f, %.1f, %.1f)", eye.x, eye.y, eye.z);

    float yaw_deg = cam.yaw() * kRadToDeg;
    if (ImGui::DragFloat("Yaw (deg)", &yaw_deg, 0.5f, -360.0f, 360.0f, "%.1f")) {
        cam.look_along(yaw_deg * kDegToRad, cam.pitch());
    }

    float pitch_deg = cam.pitch() * kRadToDeg;
    if (ImGui::DragFloat("Pitch (deg)", &pitch_deg, 0.5f, -85.0f, 85.0f, "%.1f")) {
        cam.look_along(cam.yaw(), std::clamp(pitch_deg * kDegToRad, -1.5f, 1.5f));
    }

    ImGui::DragFloat("Distance", &cam.distance, std::max(1.0f, cam.distance * 0.01f), scene.zoom_min,
                     scene.zoom_max, "%.1f");

    float fov_deg = cam.fov * kRadToDeg;
    if (ImGui::SliderFloat("Vertical FOV", &fov_deg, 15.0f, 120.0f, "%.1f deg")) {
        cam.fov = fov_deg * kDegToRad;
    }

    if (ImGui::CollapsingHeader("Zoom Limits")) {
        ImGui::DragFloat("Min zoom", &scene.zoom_min, 1.0f, 0.1f, scene.zoom_max, "%.1f");
        ImGui::DragFloat("Max zoom", &scene.zoom_max, 50.0f, scene.zoom_min, 1e6f, "%.1f");
        cam.distance = std::clamp(cam.distance, scene.zoom_min, scene.zoom_max);
    }

    if (ImGui::Button("Copy as --camera")) {
        char buf[160];
        std::snprintf(buf, sizeof(buf), "--camera %.1f,%.1f,%.1f,%.1f,%.1f,%.1f", cam.pivot.x, cam.pivot.y,
                      cam.pivot.z, cam.yaw() * kRadToDeg, cam.pitch() * kRadToDeg, cam.distance);
        ImGui::SetClipboardText(buf);
    }
    help_marker("Copies --camera x,y,z,yaw,pitch,distance to the clipboard.");
}

} // namespace

void add_render_panels(DebugHud& hud) {
    hud.add_panel("View/Render", draw_render_panel);
    hud.add_panel("View/LOD & Mipmaps", draw_detail_panel);
    hud.add_panel("View/Camera", draw_camera_panel);
}

} // namespace oe::viewer

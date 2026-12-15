#include "audio.hpp"
#include "debug_hud.hpp"
#include "panels.hpp"
#include "scene.hpp"

#include "oe/audio/ambience.hpp"
#include "oe/audio/engine.hpp"
#include "oe/audio/fire.hpp"
#include "oe/audio/library.hpp"
#include "oe/render/math.hpp"

#include "imgui.h"

#include <algorithm>
#include <array>
#include <cinttypes>
#include <cstdio>
#include <vector>

namespace oe::viewer {
using render::operator*;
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

const char* bus_name(audio::Bus bus) {
    switch (bus) {
    case audio::Bus::Effects: return "Effects";
    case audio::Bus::Ambience: return "Ambience";
    case audio::Bus::Music: return "Music";
    case audio::Bus::Voice: return "Voice";
    case audio::Bus::Interface: return "Interface";
    }
    return "?";
}

bool project_world(const Mat4& vp, Vec3 p, ImVec2 display, ImVec2& out) {
    const float x = vp.m[0][0] * p.x + vp.m[0][1] * p.y + vp.m[0][2] * p.z + vp.m[0][3];
    const float y = vp.m[1][0] * p.x + vp.m[1][1] * p.y + vp.m[1][2] * p.z + vp.m[1][3];
    const float w = vp.m[3][0] * p.x + vp.m[3][1] * p.y + vp.m[3][2] * p.z + vp.m[3][3];
    if (w <= 0.001f) {
        return false;
    }
    const float ndc_x = x / w;
    const float ndc_y = y / w;
    if (ndc_x < -1.1f || ndc_x > 1.1f || ndc_y < -1.1f || ndc_y > 1.1f) {
        return false;
    }
    out.x = (ndc_x * 0.5f + 0.5f) * display.x;
    out.y = (0.5f - ndc_y * 0.5f) * display.y;
    return true;
}

void draw_audio_panel(DebugContext& ctx) {
    if (!ctx.audio) {
        ImGui::TextDisabled("Audio disabled (start with --audio on a map).");
        return;
    }

    ViewerAudio& va = *ctx.audio;
    audio::Engine& engine = va.engine();
    const audio::EngineConfig& cfg = engine.config();
    const audio::EngineStats st = engine.stats();

    // ---- Device & Listener ----
    if (ImGui::CollapsingHeader("Device & Listener", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::Text("Device: %s (%u Hz, %u frames)", va.device_name().c_str(), va.device_sample_rate(),
                    va.device_buffer_frames());
        ImGui::Text("Engine: %u Hz", engine.sample_rate());
        const audio::Listener l = va.last_listener();
        ImGui::Text("Listener: (%.1f, %.1f, %.1f)", l.position.x, l.position.y, l.position.z);
    }

    // ---- Volumes & Mute ----
    if (ImGui::CollapsingHeader("Volumes", ImGuiTreeNodeFlags_DefaultOpen)) {
        bool master_muted = va.master_muted();
        if (ImGui::Checkbox("Mute##master", &master_muted)) {
            va.set_master_muted(master_muted);
        }
        ImGui::SameLine();
        float master_vol = va.master_volume();
        ImGui::BeginDisabled(master_muted);
        if (ImGui::SliderFloat("Master", &master_vol, 0.0f, 2.0f, "%.2f")) {
            va.set_master_volume(master_vol);
        }
        ImGui::EndDisabled();
        help_marker("Linear master gain applied before the output peak limiter.");

        static constexpr std::array<audio::Bus, audio::kBusCount> kBuses = {
            audio::Bus::Effects, audio::Bus::Ambience, audio::Bus::Music, audio::Bus::Voice, audio::Bus::Interface,
        };
        for (audio::Bus bus : kBuses) {
            ImGui::PushID(static_cast<int>(bus));
            bool muted = va.bus_muted(bus);
            if (ImGui::Checkbox("##mute", &muted)) {
                va.set_bus_muted(bus, muted);
            }
            ImGui::SameLine();
            float vol = va.bus_volume(bus);
            ImGui::BeginDisabled(muted);
            if (ImGui::SliderFloat(bus_name(bus), &vol, 0.0f, 2.0f, "%.2f")) {
                va.set_bus_volume(bus, vol);
            }
            ImGui::EndDisabled();
            ImGui::PopID();
        }
    }

    // ---- Doppler ----
    if (ImGui::CollapsingHeader("Doppler", ImGuiTreeNodeFlags_DefaultOpen)) {
        bool doppler = va.doppler_enabled();
        if (ImGui::Checkbox("Doppler enabled", &doppler)) {
            va.set_doppler_enabled(doppler);
        }
        float scale = va.doppler_scale();
        ImGui::BeginDisabled(!doppler);
        if (ImGui::SliderFloat("Doppler factor", &scale, 0.0f, 5.0f, "%.2f")) {
            va.set_doppler_scale(scale);
        }
        ImGui::EndDisabled();
        help_marker("Pitch shift scale for moving sources (1.0 = physical at 343 m/s).");
        ImGui::Text("Speed of sound: %.0f u/s", cfg.speed_of_sound);
    }

    // ---- Voices & Mixer Cost ----
    if (ImGui::CollapsingHeader("Voices & Mixer Cost", ImGuiTreeNodeFlags_DefaultOpen)) {
        const std::uint32_t virtual_voices = st.voices >= st.mixed ? st.voices - st.mixed : 0;
        ImGui::Text("Voices active: %u / %u", st.voices, cfg.max_voices);
        ImGui::Text("Voices mixed:  %u / %u (peak %u)", st.mixed, cfg.max_mixed, st.peak_mixed);
        ImGui::Text("Virtual: %u  |  Stolen: %" PRIu64 "  |  Dropped: %" PRIu64, virtual_voices, st.voices_stolen,
                    st.voices_dropped);
        help_marker("Virtual: active voices outside the mix limit. Stolen: evicted from mix mid-play. Dropped: "
                    "not started because all voice slots were full.");

        static std::uint64_t prev_render_ns = 0;
        static std::uint64_t prev_frames = 0;
        static double live_pct = 0.0;
        if (st.frames_rendered > prev_frames && st.render_ns >= prev_render_ns) {
            const double d_sec = static_cast<double>(st.frames_rendered - prev_frames) / engine.sample_rate();
            const double d_cpu = static_cast<double>(st.render_ns - prev_render_ns) / 1e9;
            if (d_sec > 0.0) {
                live_pct = 100.0 * d_cpu / d_sec;
            }
            prev_render_ns = st.render_ns;
            prev_frames = st.frames_rendered;
        }
        const double total_sec =
            engine.sample_rate() > 0 ? static_cast<double>(st.frames_rendered) / engine.sample_rate() : 0.0;
        const double avg_pct = total_sec > 0.0 ? 100.0 * (static_cast<double>(st.render_ns) / 1e9) / total_sec : 0.0;
        ImGui::Text("Mixer CPU: %.2f%% live (%.2f%% avg of 1 core)", live_pct, avg_pct);
        ImGui::Text("Rendered: %.1f s  |  Underruns: %" PRIu64 "  |  Deferred cmds: %" PRIu64, total_sec,
                    st.stream_underruns, st.commands_deferred);

        const auto lib = va.library().stats();
        ImGui::Text("Library: %zu clips (%.1f MB), %zu failed", lib.clips, static_cast<double>(lib.bytes) / 1e6,
                    lib.failed);
    }

    // ---- Playing Voices ----
    if (ImGui::CollapsingHeader("Playing Voices")) {
        static std::vector<audio::VoiceInfo> voices;
        engine.active_voices(voices);
        ImGui::Text("Active voices: %zu", voices.size());
        if (ImGui::BeginTable("##voices", 6,
                              ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY,
                              ImVec2(0, 160))) {
            ImGui::TableSetupColumn("Id", ImGuiTableColumnFlags_WidthFixed, 42.0f);
            ImGui::TableSetupColumn("Bus", ImGuiTableColumnFlags_WidthFixed, 64.0f);
            ImGui::TableSetupColumn("Pri", ImGuiTableColumnFlags_WidthFixed, 32.0f);
            ImGui::TableSetupColumn("State", ImGuiTableColumnFlags_WidthFixed, 48.0f);
            ImGui::TableSetupColumn("Gain", ImGuiTableColumnFlags_WidthFixed, 48.0f);
            ImGui::TableSetupColumn("Position");
            ImGui::TableHeadersRow();
            for (const audio::VoiceInfo& v : voices) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::Text("%u", v.id.index);
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(bus_name(v.params.bus));
                ImGui::TableNextColumn();
                ImGui::Text("%u", v.params.priority);
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(v.mixed ? "mix" : "virt");
                ImGui::TableNextColumn();
                ImGui::Text("%.3f", v.loudness);
                ImGui::TableNextColumn();
                if (v.params.positional) {
                    ImGui::Text("(%.0f, %.0f, %.0f)", v.params.position.x, v.params.position.y, v.params.position.z);
                } else {
                    ImGui::TextDisabled("2D");
                }
            }
            ImGui::EndTable();
        }
    }

    // ---- Ambience Areas ----
    static bool draw_ambience_names = true;
    static std::vector<audio::AmbientField::AreaInfo> areas;
    va.ambience().areas(areas);
    if (ImGui::CollapsingHeader("Ambience Areas", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::Text("Areas: %zu (%zu inside)", va.ambience().size(), va.ambience().areas_around_listener());
        ImGui::SameLine();
        ImGui::Checkbox("Draw names in world", &draw_ambience_names);

        std::sort(areas.begin(), areas.end(),
                  [](const audio::AmbientField::AreaInfo& a, const audio::AmbientField::AreaInfo& b) {
                      if (a.inside != b.inside) {
                          return a.inside;
                      }
                      return a.distance < b.distance;
                  });
        if (ImGui::BeginTable("##ambience", 4,
                              ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY,
                              ImVec2(0, 140))) {
            ImGui::TableSetupColumn("Name");
            ImGui::TableSetupColumn("Dist", ImGuiTableColumnFlags_WidthFixed, 64.0f);
            ImGui::TableSetupColumn("Spread", ImGuiTableColumnFlags_WidthFixed, 52.0f);
            ImGui::TableSetupColumn("Position");
            ImGui::TableHeadersRow();
            for (const auto& a : areas) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(a.name.empty() ? "<unnamed>" : a.name.c_str());
                ImGui::TableNextColumn();
                if (a.inside) {
                    ImGui::TextUnformatted("inside");
                } else {
                    ImGui::Text("%.0f", a.distance);
                }
                ImGui::TableNextColumn();
                ImGui::Text("%.2f", a.spread);
                ImGui::TableNextColumn();
                ImGui::Text("(%.0f, %.0f, %.0f)", a.position.x, a.position.y, a.position.z);
            }
            ImGui::EndTable();
        }
    }

    if (draw_ambience_names && !areas.empty()) {
        const ImVec2 display = ImGui::GetIO().DisplaySize;
        if (display.x > 0.0f && display.y > 0.0f) {
            const float aspect = display.x / display.y;
            const Mat4 vp = ctx.scene.camera.projection(aspect) * ctx.scene.camera.view();
            ImDrawList* bg = ImGui::GetBackgroundDrawList();
            for (const auto& a : areas) {
                if (!a.inside && a.distance > 6000.0f) {
                    continue;
                }
                ImVec2 screen;
                if (project_world(vp, a.position, display, screen)) {
                    const char* label = a.name.empty() ? "<unnamed>" : a.name.c_str();
                    const ImU32 color = a.inside ? IM_COL32(120, 255, 140, 255) : IM_COL32(255, 230, 130, 230);
                    bg->AddText({screen.x + 1.0f, screen.y + 1.0f}, IM_COL32(0, 0, 0, 200), label);
                    bg->AddText(screen, color, label);
                }
            }
        }
    }

    // ---- Fire Sounds ----
    if (ImGui::CollapsingHeader("Fire Sounds", ImGuiTreeNodeFlags_DefaultOpen)) {
        audio::FireSounds* fs = va.fire_sounds();
        if (!fs) {
            ImGui::TextDisabled("Fire sounds loading...");
        } else {
            auto& fset = fs->settings();
            ImGui::SliderFloat("Fire volume", &fset.volume, 0.0f, 2.0f, "%.2f");
            const auto& fst = fs->stats();
            ImGui::Text("Fires: %u  |  Clusters: %u (%u heard)  |  Loops: %u", fst.fires, fst.clusters,
                        fst.clusters_heard, fst.loops);
            ImGui::Text("Streams: %u  |  Events waiting: %u  |  Played: %" PRIu64 "  |  %.1f us/frame",
                        fst.streams_heard, fst.events_waiting, fst.events_played, va.fire_update_us());
            const auto& heard = fs->heard();
            if (!heard.empty() &&
                ImGui::BeginTable("##fire_heard", 4,
                                  ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY,
                                  ImVec2(0, 100))) {
                ImGui::TableSetupColumn("Fires", ImGuiTableColumnFlags_WidthFixed, 44.0f);
                ImGui::TableSetupColumn("Radius", ImGuiTableColumnFlags_WidthFixed, 54.0f);
                ImGui::TableSetupColumn("Level", ImGuiTableColumnFlags_WidthFixed, 54.0f);
                ImGui::TableSetupColumn("Position");
                ImGui::TableHeadersRow();
                for (const auto& h : heard) {
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::Text("%u", h.fires);
                    ImGui::TableNextColumn();
                    ImGui::Text("%.0f", h.radius);
                    ImGui::TableNextColumn();
                    ImGui::Text("%.3f", h.level);
                    ImGui::TableNextColumn();
                    ImGui::Text("(%.0f, %.0f, %.0f)", h.position.x, h.position.y, h.position.z);
                }
                ImGui::EndTable();
            }
        }
    }
}

} // namespace

void add_audio_panels(DebugHud& hud) {
    hud.add_panel("Audio/Audio", draw_audio_panel);
}

} // namespace oe::viewer

#include "debug_hud.hpp"
#include "fire_debug.hpp"
#include "fire_demo.hpp"
#include "panels.hpp"
#include "scene.hpp"
#include "sim_view.hpp"

#include "oe/model/fire_data.hpp"
#include "oe/render/math.hpp"
#include "oe/render/terrain.hpp"
#include "oe/sim/commands.hpp"
#include "oe/sim/fire.hpp"
#include "oe/sim/runner.hpp"

#include "imgui.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>

namespace oe::viewer {
namespace {

using render::operator+;
using render::operator-;
using render::operator*;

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

struct Ray {
    Vec3 origin, direction;
};

Ray camera_ray(const Scene& scene, float x, float y, float width, float height) {
    const auto& cam = scene.camera;
    const Vec3 eye = cam.eye();
    const Vec3 forward = render::normalize(cam.target - eye);
    Vec3 right = render::cross(forward, Vec3{0, 0, 1});
    right = render::length(right) > 1e-6f ? render::normalize(right) : Vec3{1, 0, 0};
    const Vec3 up = render::cross(right, forward);
    const float w = std::max(width, 1.0f);
    const float h = std::max(height, 1.0f);
    const float aspect = w / h;
    const float tan_half = std::tan(cam.vertical_fov * 0.5f);
    const float nx = 2.0f * x / w - 1.0f;
    const float ny = 1.0f - 2.0f * y / h;
    return {eye, render::normalize(forward + right * (nx * tan_half * aspect) + up * (ny * tan_half))};
}

std::optional<Vec3> ray_ground_hit(const Scene& scene, const Ray& ray) {
    if (std::abs(ray.direction.z) < 1e-5f) {
        return std::nullopt;
    }
    float z_plane = scene.camera.target.z;
    if (scene.terrain) {
        if (auto h = render::terrain_height(*scene.terrain, scene.camera.target.x, scene.camera.target.y)) {
            z_plane = *h;
        }
    }
    float t = (z_plane - ray.origin.z) / ray.direction.z;
    if (t <= 0.0f) {
        return std::nullopt;
    }
    Vec3 p = ray.origin + ray.direction * t;
    if (scene.terrain) {
        for (int i = 0; i < 4; ++i) {
            if (auto h = render::terrain_height(*scene.terrain, p.x, p.y)) {
                t = (*h - ray.origin.z) / ray.direction.z;
                if (t <= 0.0f) {
                    return std::nullopt;
                }
                p = ray.origin + ray.direction * t;
            }
        }
    }
    return p;
}

bool contains_ci(std::string_view hay, std::string_view needle) {
    if (needle.empty()) {
        return true;
    }
    auto it = std::search(hay.begin(), hay.end(), needle.begin(), needle.end(), [](char a, char b) {
        return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
    });
    return it != hay.end();
}

const char* agent_label(sim::Agent a) {
    switch (a) {
    case sim::Agent::WaterJet:
        return "WaterJet";
    case sim::Agent::WaterSpray:
        return "WaterSpray";
    case sim::Agent::FoamA:
        return "FoamA";
    case sim::Agent::FoamB:
        return "FoamB";
    case sim::Agent::CO2:
        return "CO2";
    case sim::Agent::Powder:
        return "Powder";
    case sim::Agent::PowderD:
        return "PowderD";
    case sim::Agent::WetChemical:
        return "WetChemical";
    case sim::Agent::Count:
        break;
    }
    return "?";
}

const char* agent_key(sim::Agent a) {
    switch (a) {
    case sim::Agent::WaterJet:
        return "water_jet";
    case sim::Agent::WaterSpray:
        return "water_spray";
    case sim::Agent::FoamA:
        return "foam_a";
    case sim::Agent::FoamB:
        return "foam_b";
    case sim::Agent::CO2:
        return "co2";
    case sim::Agent::Powder:
        return "powder";
    case sim::Agent::PowderD:
        return "powder_d";
    case sim::Agent::WetChemical:
        return "wet_chemical";
    case sim::Agent::Count:
        break;
    }
    return "";
}

const char* class_key(model::FireClass c) {
    switch (c) {
    case model::FireClass::Solid:
        return "solid";
    case model::FireClass::Liquid:
        return "liquid";
    case model::FireClass::Gas:
        return "gas";
    case model::FireClass::Metal:
        return "metal";
    case model::FireClass::Electrical:
        return "electrical";
    case model::FireClass::CookingOil:
        return "cooking_oil";
    case model::FireClass::Count:
        break;
    }
    return "";
}

const char* burn_status_label(sim::BurnStatus s) {
    switch (s) {
    case sim::BurnStatus::Normal:
        return "Normal";
    case sim::BurnStatus::HalfBurned:
        return "HalfBurned";
    case sim::BurnStatus::FullBurned:
        return "FullBurned";
    }
    return "?";
}

// The stand-in fire's --fire-test scenes and hoses (without --sim).
void draw_stand_in_tools(DebugContext& ctx) {
    FireDemo& fire = *ctx.fire;
    ImGui::Separator();
    static int agent = 0;
    const char* agents = "Off\0Water jet\0Water spray\0Foam\0Powder\0CO2\0";
    const auto kind_of = [](int choice) -> std::optional<model::AgentKind> {
        switch (choice) {
        case 1:
        case 2:
            return model::AgentKind::Water;
        case 3:
            return model::AgentKind::Foam;
        case 4:
            return model::AgentKind::Powder;
        case 5:
            return model::AgentKind::CO2;
        default:
            return std::nullopt;
        }
    };
    if (ImGui::Combo("Hose on every fire", &agent, agents)) {
        fire.hose_all(ctx.scene, kind_of(agent), agent == 2);
    }
    if (ImGui::Button("Clear fires")) {
        fire.clear(ctx.scene);
        agent = 0;
    }
    ImGui::SameLine();
    ImGui::Text("%zu burning", fire.fire_count());

    if (!ImGui::CollapsingHeader("Fire test (--fire-test)")) {
        return;
    }
    static int type = 0, test_agent = 0, event = 0;
    ImGui::Combo("Fire", &type, "Solid\0Plastic\0Liquid\0Gas\0Electrical\0Vegetation\0Metal\0All seven\0");
    ImGui::Combo("Agent", &test_agent, agents);
    ImGui::Combo("Event", &event, "None\0Explosion\0Flare-up\0Arc\0");
    if (ImGui::Button("Start test here")) {
        FireTestConfig test;
        test.all_types = type == 7;
        test.has_fire = !test.all_types;
        if (test.has_fire) {
            test.type = static_cast<model::FireType>(type);
        }
        test.agent = kind_of(test_agent);
        test.agent_spray = test_agent == 2;
        if (event > 0) {
            test.event = event == 1   ? model::FireEventKind::Explosion
                         : event == 2 ? model::FireEventKind::FlareUp
                                      : model::FireEventKind::Arc;
        }
        fire.start_test(ctx.scene, test);
        agent = 0;
    }
    help_marker("Full-grown fires of fixed size at the camera target; they do not burn out.");
}

std::string dump_params_json(const sim::FireParams& params, bool modified_only) {
    const sim::FireParams defaults;
    std::string out = "{\n";
    bool first = true;
    for (const auto& info : sim::FireParams::table()) {
        const auto cur = params.get(info.name);
        const auto def = defaults.get(info.name);
        if (!cur) {
            continue;
        }
        if (modified_only && def && std::abs(*cur - *def) <= 1e-6f * std::max(1.0f, std::abs(*def))) {
            continue;
        }
        if (!first) {
            out += ",\n";
        }
        first = false;
        char num[64];
        std::snprintf(num, sizeof num, "%g", static_cast<double>(*cur));
        out += "  \"";
        out += info.name;
        out += "\": ";
        out += num;
    }
    out += "\n}\n";
    return out;
}

void draw_fire_panel(DebugContext& ctx) {
    static int demo_count = 60;
    static float explode_force = 1000.0f;
    static bool arm_ignite = false;
    static bool arm_explode = false;
    static bool params_loaded = false;
    static sim::FireParams ui_params;
    static int selected_category = 0;
    static char param_filter[64] = "";
    static bool dump_modified_only = true;
    static double copied_until = -1.0;

    // 1. Visual & Overlay
    if (ctx.fire) {
        int q = static_cast<int>(ctx.fire->quality());
        const char* q_names[] = {"Off", "Low", "High"};
        if (ImGui::Combo("Fire quality", &q, q_names, 3)) {
            ctx.fire->set_quality(static_cast<render::FireQuality>(q));
        }
        help_marker("Matches --fire off|low|high: Off disables fire particles, Low caps lights/particles and "
                    "disables haze.");
    }

    sim::SimRunner* runner = ctx.sim.runner();
    if (!runner) {
        if (ctx.fire) {
            ImGui::Separator();
            int t = static_cast<int>(ctx.fire->next_type());
            const char* types[] = {"Solid", "Plastic", "Liquid", "Gas", "Electrical", "Vegetation", "Metal"};
            if (ImGui::Combo("Next fire type", &t, types, 7)) {
                ctx.fire->set_next_type(static_cast<model::FireType>(t));
            }
            ImGui::InputInt("Demo fires", &demo_count);
            demo_count = std::clamp(demo_count, 1, 500);
            if (ImGui::Button("Ignite demo fires")) {
                ctx.fire->retrigger_demo(ctx.scene, static_cast<std::uint32_t>(demo_count));
            }
            ImGui::TextDisabled("Stand-in mode (no --sim). Keys: X ignite, M type, C explode, U hose.");
            draw_stand_in_tools(ctx);
        } else {
            ImGui::TextDisabled("No fire effects or simulation active.");
        }
        return;
    }

    // Sim mode
    bool overlay = ctx.sim.fire_debug().visible();
    if (ImGui::Checkbox("3D Fire Debug Overlay (P)", &overlay)) {
        ctx.sim.fire_debug().set_visible(overlay);
    }

    const sim::SimRunner::View view = runner->view();
    const sim::Snapshot* snap = view.latest.get();
    if (!snap) {
        ImGui::TextDisabled("Waiting for simulation snapshot...");
        return;
    }

    if (!params_loaded) {
        runner->request_fire_params();
        params_loaded = true;
    }
    if (snap->fire_params) {
        ui_params = *snap->fire_params;
    }

    // Handle armed world click
    if ((arm_ignite || arm_explode) && !ImGui::GetIO().WantCaptureMouse &&
        ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        const ImGuiViewport* vp = ImGui::GetMainViewport();
        const ImVec2 mp = ImGui::GetMousePos();
        const Ray ray = camera_ray(ctx.scene, mp.x - vp->Pos.x, mp.y - vp->Pos.y, vp->Size.x, vp->Size.y);
        const std::optional<Vec3> hit = ray_ground_hit(ctx.scene, ray);
        if (arm_ignite) {
            ctx.sim.fire_debug().ignite_at(ray.origin, ray.direction, hit, *snap, *runner);
            arm_ignite = false;
        } else if (arm_explode && hit) {
            runner->submit(sim::cmd::ExplodeAt{*hit + Vec3{0, 0, 30.0f}, explode_force, 0.0f});
            arm_explode = false;
        }
    }

    // 2. Ignite, Explode & Demo
    if (ImGui::CollapsingHeader("Actions & Wind", ImGuiTreeNodeFlags_DefaultOpen)) {
        const auto& sel = ctx.sim.selection();
        ImGui::BeginDisabled(sel.empty());
        if (ImGui::Button("Ignite selection")) {
            for (const sim::ObjectId id : sel) {
                runner->submit(sim::cmd::Ignite{id, sim::kNoFire, 0.0f});
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Stop selection")) {
            for (const sim::ObjectId id : sel) {
                runner->submit(sim::cmd::StopBurning{id, sim::kNoFire});
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Explode selection")) {
            for (const sim::ObjectId id : sel) {
                runner->submit(sim::cmd::Explode{id, explode_force});
            }
        }
        ImGui::EndDisabled();

        if (ImGui::Checkbox("Arm Ignite Click (N)", &arm_ignite)) {
            if (arm_ignite) {
                arm_explode = false;
            }
        }
        ImGui::SameLine();
        if (ImGui::Checkbox("Arm Explode Click (C)", &arm_explode)) {
            if (arm_explode) {
                arm_ignite = false;
            }
        }
        ImGui::SetNextItemWidth(120.0f);
        ImGui::InputFloat("Explode force", &explode_force, 100.0f, 500.0f, "%.0f");
        help_marker("0 uses the material's force (or explosion_default_force).");

        if (ImGui::Button("Extinguish All Fires")) {
            runner->submit(sim::cmd::ExtinguishAll{});
        }

        ImGui::SetNextItemWidth(100.0f);
        ImGui::InputInt("##demo_count", &demo_count);
        demo_count = std::clamp(demo_count, 1, 500);
        ImGui::SameLine();
        if (ImGui::Button("Ignite N Nearest")) {
            ctx.sim.ignite_near(ctx.scene.camera.target, static_cast<std::uint32_t>(demo_count));
        }

        float wind_speed = snap->wind_speed;
        float wind_deg =
            std::atan2(snap->wind_direction.y, snap->wind_direction.x) * (180.0f / std::numbers::pi_v<float>);
        if (wind_deg < 0.0f) {
            wind_deg += 360.0f;
        }
        bool wind_changed = false;
        ImGui::SetNextItemWidth(110.0f);
        wind_changed |= ImGui::SliderFloat("Wind (m/s)", &wind_speed, 0.0f, 30.0f, "%.1f");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(110.0f);
        wind_changed |= ImGui::SliderFloat("Dir (deg)", &wind_deg, 0.0f, 360.0f, "%.0f");
        if (wind_changed) {
            const float rad = wind_deg * (std::numbers::pi_v<float> / 180.0f);
            runner->submit(sim::cmd::SetWind{{std::cos(rad), std::sin(rad), 0.0f}, wind_speed});
        }
    }

    // 3. Stats & Per-Fire Inspector
    if (ImGui::CollapsingHeader("Statistics", ImGuiTreeNodeFlags_DefaultOpen)) {
        float total_mw = 0.0f;
        for (const auto& e : snap->fire_emitters) {
            total_mw += e.heat_release;
        }
        ImGui::Text("Emitters: %zu (%.2f MW)  |  Heating: %zu  |  Burnt: %zu", snap->fire_emitters.size(),
                    static_cast<double>(total_mw), snap->ignition_progress.size(), snap->burn_amounts.size());
        const sim::FireStats& fs = snap->fire_stats;
        ImGui::Text("Fire tick: %.3f ms (spread %.3f, obj %.3f) | fires %u, active %u, burning %u, pairs %u",
                    fs.ms, fs.spread_ms, fs.objects_ms, fs.fires, fs.active, fs.burning, fs.spread_pairs);
    }

    if (ImGui::CollapsingHeader("Per-Fire Inspector", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (!snap->watched_fires.empty()) {
            if (snap->watched_heat_dose > 0.0f || snap->watched_smoke_fed > 0.0f) {
                ImGui::Text("Person dose: heat %.1f TDU  |  smoke %.3f FED",
                            static_cast<double>(snap->watched_heat_dose),
                            static_cast<double>(snap->watched_smoke_fed));
            }
            for (const auto& f : snap->watched_fires) {
                ImGui::PushID(static_cast<int>(f.id.value));
                ImGui::Text("[%u] %s (%s / %s, mat: %s)", f.id.value, f.name.c_str(),
                            model::fire_category_name(f.category).data(),
                            model::fire_class_name(f.fire_class).data(), f.material.c_str());
                ImGui::Text("  State: %s%s%s%s | Q: %.2f / %.2f MW | Fuel: %.0f / %.0f MJ (%.0f%%)",
                            f.burning ? "BURNING" : (f.burnt_out ? "BURNT OUT" : "idle"),
                            f.inside ? " inside" : "", f.live ? " LIVE" : "", f.active ? "" : " disabled",
                            static_cast<double>(f.heat_release), static_cast<double>(f.peak),
                            static_cast<double>(f.fuel_mj), static_cast<double>(f.start_fuel_mj),
                            static_cast<double>(f.fuel * 100.0f));
                ImGui::Text("  Dose: %.1f / %.1f kJ/m^2 | Residual: %.2f | Temp: %.0f / %.0f",
                            static_cast<double>(f.ignition_dose), static_cast<double>(f.ignition_energy),
                            static_cast<double>(f.residual_heat), static_cast<double>(f.temperature),
                            static_cast<double>(f.max_temperature));
                if (ImGui::SmallButton("Ignite")) {
                    runner->submit(sim::cmd::Ignite{f.object, f.id, 0.0f});
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("Stop")) {
                    runner->submit(sim::cmd::StopBurning{f.object, f.id});
                }
                ImGui::SameLine();
                if (ImGui::SmallButton(f.live ? "Live: ON" : "Live: OFF")) {
                    runner->submit(
                        sim::cmd::SetFireValue{f.object, f.id, sim::FireValue::Live, f.live ? 0.0f : 1.0f});
                }
                ImGui::PopID();
            }
        } else {
            if (snap->watched) {
                for (const auto& b : snap->burn_amounts) {
                    if (b.object == snap->watched) {
                        ImGui::Text("Selected %u burn: %.0f%% (%s)", b.object.value,
                                    static_cast<double>(b.amount * 100.0f), burn_status_label(b.status));
                    }
                }
            }
            if (!snap->fire_emitters.empty()) {
                const auto& e = snap->fire_emitters.front();
                ImGui::TextDisabled(
                    "Select a burnable unit for full FireInfo. First emitter [%u]: %.2f MW (%s)",
                    e.fire.value, static_cast<double>(e.heat_release),
                    model::fire_category_name(e.category).data());
            } else {
                ImGui::TextDisabled("No selection fires and no active emitters.");
            }
        }
    }

    // 4. Live Balance Tuning
    if (ImGui::CollapsingHeader("Live Balance Tuning (FireParams)")) {
        auto edit_param = [&](const char* label, const char* name, float step, float min_v, float max_v,
                              const char* fmt = "%.3g", const char* tip = nullptr) {
            float val = ui_params.get(name).value_or(0.0f);
            ImGui::SetNextItemWidth(130.0f);
            if (ImGui::DragFloat(label, &val, step, min_v, max_v, fmt)) {
                ui_params.set(name, val);
                runner->submit(sim::cmd::SetFireParam{name, val});
            }
            if (tip) {
                help_marker(tip);
            }
        };

        if (ImGui::Button("Refresh from Sim")) {
            runner->request_fire_params();
        }
        ImGui::SameLine();
        if (ImGui::Button("Reset Defaults")) {
            const sim::FireParams def;
            for (const auto& info : sim::FireParams::table()) {
                const auto cur = ui_params.get(info.name);
                const auto dv = def.get(info.name);
                if (cur && dv && *cur != *dv) {
                    ui_params.set(info.name, *dv);
                    runner->submit(sim::cmd::SetFireParam{info.name, *dv});
                }
            }
        }
        ImGui::SameLine();
        ImGui::Checkbox("Modified only", &dump_modified_only);

        if (ImGui::Button("Copy JSON")) {
            const std::string json = dump_params_json(ui_params, dump_modified_only);
            ImGui::SetClipboardText(json.c_str());
            copied_until = ImGui::GetTime() + 2.0;
        }
        ImGui::SameLine();
        if (ImGui::Button("Copy TOML")) {
            const std::string toml = ui_params.write_text();
            ImGui::SetClipboardText(toml.c_str());
            copied_until = ImGui::GetTime() + 2.0;
        }
        if (ImGui::GetTime() < copied_until) {
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(0.4f, 1.0f, 0.4f, 1.0f), "Copied!");
        }

        if (ImGui::TreeNodeEx("Time Scales & Global", ImGuiTreeNodeFlags_DefaultOpen)) {
            edit_param("Growth time scale", "fire_growth_time_scale", 0.05f, 0.1f, 10.0f, "%.2f",
                       "Speeds up ignition, t^2 growth, spread and BLEVE countdown.");
            edit_param("Burnout time scale", "fire_burnout_time_scale", 0.05f, 0.1f, 10.0f, "%.2f",
                       "Speeds up fuel consumption.");
            edit_param("Extinguish time scale", "fire_extinguish_time_scale", 0.05f, 0.1f, 10.0f, "%.2f",
                       "Speeds up knockdown suppression and overhaul cooling.");
            bool agents_on = ui_params.agents_enabled >= 0.5f;
            if (ImGui::Checkbox("Agents enabled", &agents_on)) {
                const float v = agents_on ? 1.0f : 0.0f;
                ui_params.agents_enabled = v;
                runner->submit(sim::cmd::SetFireParam{"agents_enabled", v});
            }
            ImGui::SameLine();
            bool ign_all = ui_params.burn_ignites_all >= 0.5f;
            if (ImGui::Checkbox("Burn() ignites all", &ign_all)) {
                const float v = ign_all ? 1.0f : 0.0f;
                ui_params.burn_ignites_all = v;
                runner->submit(sim::cmd::SetFireParam{"burn_ignites_all", v});
            }
            ImGui::TreePop();
        }

        if (ImGui::TreeNode("Spread & Radiation")) {
            edit_param("Radiated fraction", "radiated_fraction", 0.01f, 0.0f, 1.0f);
            edit_param("Flame contact flux (kW/m^2)", "flame_contact_flux", 1.0f, 1.0f, 200.0f, "%.1f");
            edit_param("Min flux cutoff (kW/m^2)", "min_flux", 0.05f, 0.05f, 10.0f, "%.2f");
            edit_param("Wall factor", "wall_factor", 0.01f, 0.0f, 1.0f, "%.2f");
            edit_param("Wind spread (1/(km/h))", "wind_spread", 0.002f, 0.0f, 0.2f, "%.3f");
            edit_param("Wind min factor", "wind_min_factor", 0.01f, 0.0f, 1.0f, "%.2f");
            edit_param("Spread interval (s)", "spread_interval", 0.05f, 0.05f, 2.0f, "%.2f");
            ImGui::TreePop();
        }

        if (ImGui::TreeNode("Extinguishing & Overhaul")) {
            edit_param("Critical fraction", "critical_fraction", 0.01f, 0.0f, 1.0f, "%.2f");
            edit_param("Knockdown below", "knockdown_below_fraction", 0.001f, 0.0001f, 0.1f, "%.4f");
            edit_param("Reignite residual heat", "reignite_residual_heat", 0.01f, 0.0f, 1.0f, "%.2f");
            edit_param("Reignite delay (s)", "reignite_delay", 1.0f, 1.0f, 300.0f, "%.1f");
            edit_param("Residual cooldown (s)", "residual_cooldown_time", 5.0f, 5.0f, 1800.0f, "%.0f");
            edit_param("Hand range (wu)", "hand_range", 10.0f, 50.0f, 2000.0f, "%.0f");
            edit_param("Cannon range (wu)", "cannon_range", 50.0f, 100.0f, 10000.0f, "%.0f");
            ImGui::TreePop();
        }

        if (ImGui::TreeNode("Categories (cat.*)")) {
            const char* cat_name =
                model::fire_category_name(static_cast<model::FireCategory>(selected_category)).data();
            if (ImGui::BeginCombo("Category", cat_name)) {
                for (std::size_t i = 0; i < model::kFireCategoryCount; ++i) {
                    const char* cn = model::fire_category_name(static_cast<model::FireCategory>(i)).data();
                    if (ImGui::Selectable(cn, selected_category == static_cast<int>(i))) {
                        selected_category = static_cast<int>(i);
                    }
                }
                ImGui::EndCombo();
            }
            const std::string prefix =
                std::string("cat.") +
                std::string(model::fire_category_name(static_cast<model::FireCategory>(selected_category))) +
                ".";
            auto cat_edit = [&](const char* label, const char* field, float step, float min_v, float max_v,
                                const char* fmt = "%.3g") {
                const std::string full = prefix + field;
                edit_param(label, full.c_str(), step, min_v, max_v, fmt);
            };
            cat_edit("Peak (MW)", "peak_mw", 0.1f, 0.01f, 200.0f, "%.2f");
            cat_edit("Time to peak (s)", "time_to_peak_s", 1.0f, 0.5f, 3600.0f, "%.1f");
            cat_edit("Fuel load (MJ)", "fuel_mj", 50.0f, 1.0f, 500000.0f, "%.0f");
            cat_edit("Critical flux (kW/m^2)", "critical_flux", 0.5f, 0.5f, 100.0f, "%.1f");
            cat_edit("Ignition energy (kJ/m^2)", "ignition_energy", 10.0f, 1.0f, 20000.0f, "%.0f");
            cat_edit("Knockdown time (s)", "knockdown_time_s", 1.0f, 0.5f, 600.0f, "%.1f");
            cat_edit("Overhaul time (s)", "overhaul_time_s", 1.0f, 0.0f, 600.0f, "%.1f");
            cat_edit("Soot yield (g/g)", "soot_yield", 0.002f, 0.0f, 0.5f, "%.3f");
            cat_edit("Toxicity", "toxicity", 0.05f, 0.0f, 10.0f, "%.2f");
            ImGui::TreePop();
        }

        if (ImGui::TreeNode("Agents Matrix (agent.*)")) {
            if (ImGui::BeginTable("agents_table", 8,
                                  ImGuiTableFlags_Borders | ImGuiTableFlags_SizingFixedFit)) {
                ImGui::TableSetupColumn("Agent");
                ImGui::TableSetupColumn("Cools");
                ImGui::TableSetupColumn("A:Solid");
                ImGui::TableSetupColumn("B:Liquid");
                ImGui::TableSetupColumn("C:Gas");
                ImGui::TableSetupColumn("D:Metal");
                ImGui::TableSetupColumn("E:Elec");
                ImGui::TableSetupColumn("F:Oil");
                ImGui::TableHeadersRow();
                for (std::size_t a = 0; a < sim::kAgentCount; ++a) {
                    const auto ag = static_cast<sim::Agent>(a);
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    ImGui::TextUnformatted(agent_label(ag));

                    ImGui::TableSetColumnIndex(1);
                    ImGui::PushID(static_cast<int>(a * 16));
                    bool cools = ui_params.agents[a].cools >= 0.5f;
                    if (ImGui::Checkbox("##cools", &cools)) {
                        const float v = cools ? 1.0f : 0.0f;
                        ui_params.agents[a].cools = v;
                        runner->submit(
                            sim::cmd::SetFireParam{std::string("agent.") + agent_key(ag) + ".cools", v});
                    }
                    ImGui::PopID();

                    for (std::size_t c = 0; c < model::kFireClassCount; ++c) {
                        ImGui::TableSetColumnIndex(static_cast<int>(2 + c));
                        ImGui::PushID(static_cast<int>(a * 16 + c + 1));
                        ImGui::SetNextItemWidth(52.0f);
                        float v = ui_params.agents[a].power[c];
                        if (ImGui::DragFloat("##p", &v, 0.1f, 0.0f, 100.0f, "%.1f")) {
                            ui_params.agents[a].power[c] = v;
                            const std::string name = std::string("agent.") + agent_key(ag) + "." +
                                                     class_key(static_cast<model::FireClass>(c));
                            runner->submit(sim::cmd::SetFireParam{name, v});
                        }
                        ImGui::PopID();
                    }
                }
                ImGui::EndTable();
            }
            ImGui::TreePop();
        }

        if (ImGui::TreeNode("All Parameters (search)")) {
            ImGui::InputTextWithHint("##param_filter", "Filter by name...", param_filter,
                                     sizeof param_filter);
            ImGui::BeginChild("all_params_list", ImVec2(0, 220.0f), true);
            for (const auto& info : sim::FireParams::table()) {
                if (!contains_ci(info.name, param_filter)) {
                    continue;
                }
                float val = ui_params.get(info.name).value_or(0.0f);
                ImGui::PushID(info.name.c_str());
                ImGui::SetNextItemWidth(110.0f);
                if (ImGui::InputFloat(info.name.c_str(), &val, 0.0f, 0.0f, "%.4g",
                                      ImGuiInputTextFlags_EnterReturnsTrue)) {
                    ui_params.set(info.name, val);
                    runner->submit(sim::cmd::SetFireParam{info.name, val});
                }
                if (!info.doc.empty()) {
                    help_marker((info.unit + ": " + info.doc).c_str());
                }
                ImGui::PopID();
            }
            ImGui::EndChild();
            ImGui::TreePop();
        }
    }
}

} // namespace

void add_fire_panels(DebugHud& hud) {
    hud.add_panel("Fire/Fire", draw_fire_panel, false);
}

} // namespace oe::viewer

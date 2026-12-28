#include "debug_hud.hpp"
#include "panels.hpp"
#include "scene.hpp"
#include "sim_view.hpp"

#include "oe/sim/commands.hpp"
#include "game_link.hpp"

#include "imgui.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <string>
#include <string_view>
#include <vector>

namespace oe::viewer {
namespace {

const char* kind_name(sim::ObjectKind k) {
    switch (k) {
    case sim::ObjectKind::Object: return "Object";
    case sim::ObjectKind::House: return "House";
    case sim::ObjectKind::OpenHouse: return "OpenHouse";
    case sim::ObjectKind::Vehicle: return "Vehicle";
    case sim::ObjectKind::Person: return "Person";
    }
    return "Unknown";
}

const char* role_name(sim::PersonRole r) {
    switch (r) {
    case sim::PersonRole::Unknown: return "Unknown";
    case sim::PersonRole::Civilian: return "Civilian";
    case sim::PersonRole::Squad: return "Squad";
    case sim::PersonRole::Gangster: return "Gangster";
    case sim::PersonRole::Drowning: return "Drowning";
    case sim::PersonRole::Animal: return "Animal";
    }
    return "Unknown";
}

const char* burn_status_name(sim::BurnStatus s) {
    switch (s) {
    case sim::BurnStatus::Normal: return "Normal";
    case sim::BurnStatus::HalfBurned: return "HalfBurned";
    case sim::BurnStatus::FullBurned: return "FullBurned";
    }
    return "Unknown";
}

const char* action_type_name(sim::Action::Type t) {
    switch (t) {
    case sim::Action::Type::Move: return "Move";
    case sim::Action::Type::FollowPath: return "FollowPath";
    case sim::Action::Type::Pursue: return "Pursue";
    case sim::Action::Type::Evade: return "Evade";
    case sim::Action::Type::Wait: return "Wait";
    case sim::Action::Type::TurnTo: return "TurnTo";
    case sim::Action::Type::EnterVehicle: return "EnterVehicle";
    case sim::Action::Type::LeaveVehicle: return "LeaveVehicle";
    case sim::Action::Type::Flee: return "Flee";
    case sim::Action::Type::Extinguish: return "Extinguish";
    case sim::Action::Type::Fly: return "Fly";
    case sim::Action::Type::EnterHouse: return "EnterHouse";
    case sim::Action::Type::LeaveHouse: return "LeaveHouse";
    case sim::Action::Type::PutInVehicle: return "PutInVehicle";
    case sim::Action::Type::ReturnToBase: return "ReturnToBase";
    case sim::Action::Type::DeleteOwner: return "DeleteOwner";
    case sim::Action::Type::SwitchAnim: return "SwitchAnim";
    case sim::Action::Type::GetEquipment: return "GetEquipment";
    case sim::Action::Type::RemoveEquipment: return "RemoveEquipment";
    case sim::Action::Type::UseEquipment: return "UseEquipment";
    case sim::Action::Type::CheckFreeConnector: return "CheckFreeConnector";
    case sim::Action::Type::MoveWithHose: return "MoveWithHose";
    case sim::Action::Type::Cool: return "Cool";
    case sim::Action::Type::TurnBase: return "TurnBase";
    case sim::Action::Type::Heal: return "Heal";
    case sim::Action::Type::Lift: return "Lift";
    case sim::Action::Type::UnloadPerson: return "UnloadPerson";
    case sim::Action::Type::ExecuteCommand: return "ExecuteCommand";
    case sim::Action::Type::Arrest: return "Arrest";
    case sim::Action::Type::Release: return "Release";
    case sim::Action::Type::CallDog: return "CallDog";
    case sim::Action::Type::DogSearch: return "DogSearch";
    case sim::Action::Type::Order: return "Order";
    case sim::Action::Type::EquipWeapon: return "EquipWeapon";
    case sim::Action::Type::Shoot: return "Shoot";
    case sim::Action::Type::FistFight: return "FistFight";
    case sim::Action::Type::Throw: return "Throw";
    case sim::Action::Type::PrepareAim: return "PrepareAim";
    case sim::Action::Type::AimEnd: return "AimEnd";
    case sim::Action::Type::LightOn: return "LightOn";
    case sim::Action::Type::Ladder: return "Ladder";
    case sim::Action::Type::WaterAir: return "WaterAir";
    case sim::Action::Type::ShowHide: return "ShowHide";
    case sim::Action::Type::OperatePump: return "OperatePump";
    case sim::Action::Type::CoupleHose: return "CoupleHose";
    case sim::Action::Type::UncoupleHose: return "UncoupleHose";
    case sim::Action::Type::RotateTarget: return "RotateTarget";
    case sim::Action::Type::ContaminationByObject: return "ContaminationByObject";
    case sim::Action::Type::Scene: return "Scene";
    case sim::Action::Type::Custom: return "Custom";
    case sim::Action::Type::MoveToPoint: return "MoveToPoint";
    }
    return "Unknown";
}

bool contains_icase(std::string_view hay, std::string_view needle) {
    if (needle.empty()) {
        return true;
    }
    auto it = std::search(hay.begin(), hay.end(), needle.begin(), needle.end(), [](char a, char b) {
        return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
    });
    return it != hay.end();
}

void select_single(DebugContext& ctx, sim::ObjectId id) {
    ctx.sim.set_selection({id});
    if (GameLink* r = ctx.sim.game()) {
        r->watch(id);
    }
}

void object_link_button(DebugContext& ctx, const char* label, sim::ObjectId id) {
    if (!id) {
        return;
    }
    const SimView::UnitInfo* u = ctx.sim.unit(id);
    char buf[160];
    if (u && !u->name.empty()) {
        std::snprintf(buf, sizeof(buf), "%s: #%u (%s)##link_%s_%u", label, id.value, u->name.c_str(), label,
                      id.value);
    } else {
        std::snprintf(buf, sizeof(buf), "%s: #%u##link_%s_%u", label, id.value, label, id.value);
    }
    if (ImGui::SmallButton(buf)) {
        select_single(ctx, id);
    }
}

void draw_flags_summary(std::uint32_t flags) {
    struct FlagDesc {
        std::uint32_t bit;
        const char* name;
    };
    static constexpr FlagDesc kFlags[] = {
        {sim::kHidden, "Hidden"},       {sim::kCommandable, "Commandable"},
        {sim::kInVehicle, "InVehicle"}, {sim::kUpright, "Upright"},
        {sim::kBusy, "Busy"},           {sim::kTraffic, "Traffic"},
        {sim::kInHouse, "InHouse"},     {sim::kAirborne, "Airborne"},
        {sim::kInjured, "Injured"},     {sim::kDead, "Dead"},
        {sim::kCarried, "Carried"},     {sim::kSelected, "Selected"},
        {sim::kNotSelectable, "NotSelectable"},
    };
    std::string text;
    for (const auto& f : kFlags) {
        if (flags & f.bit) {
            if (!text.empty()) {
                text += " | ";
            }
            text += f.name;
        }
    }
    if (text.empty()) {
        text = "(none)";
    }
    ImGui::TextWrapped("Flags (0x%04x): %s", flags, text.c_str());
}

void draw_object_directory(DebugContext& ctx) {
    if (!ImGui::CollapsingHeader("Select by name & All Objects")) {
        return;
    }
    static char name_buf[128] = "";
    static bool name_not_found = false;
    ImGui::SetNextItemWidth(180.0f);
    const bool enter_select = ImGui::InputText("##select_name", name_buf, sizeof(name_buf),
                                               ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    if (ImGui::Button("Select##by_name") || enter_select) {
        name_not_found = !ctx.sim.select_by_name(name_buf);
        if (!name_not_found && !ctx.sim.selection().empty()) {
            ctx.sim.game()->watch(ctx.sim.selection().front());
        }
    }
    if (name_not_found) {
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "Not found");
    }

    ctx.sim.request_object_directory(false);
    static char filter_buf[128] = "";
    static bool movers_only = false;
    static bool named_only = false;
    ImGui::SetNextItemWidth(180.0f);
    ImGui::InputTextWithHint("##obj_filter", "Filter name / id / proto...", filter_buf, sizeof(filter_buf));
    ImGui::SameLine();
    if (ImGui::Button("Refresh")) {
        ctx.sim.request_object_directory(true);
    }
    ImGui::Checkbox("Movers only", &movers_only);
    ImGui::SameLine();
    ImGui::Checkbox("Named only", &named_only);

    const auto dir = ctx.sim.object_directory();
    std::vector<std::size_t> filtered;
    filtered.reserve(dir.size());
    for (std::size_t i = 0; i < dir.size(); ++i) {
        const auto& o = dir[i];
        if (movers_only && o.kind != sim::ObjectKind::Vehicle && o.kind != sim::ObjectKind::Person) {
            continue;
        }
        if (named_only && (o.name.empty() || o.name == "unnamed")) {
            continue;
        }
        if (filter_buf[0] != '\0') {
            char id_str[16];
            std::snprintf(id_str, sizeof(id_str), "%u", o.id.value);
            if (!contains_icase(o.name, filter_buf) && !contains_icase(o.prototype, filter_buf) &&
                !contains_icase(id_str, filter_buf)) {
                continue;
            }
        }
        filtered.push_back(i);
    }

    ImGui::Text("Showing %zu / %zu objects", filtered.size(), dir.size());
    if (ImGui::BeginChild("##all_objects_list", ImVec2(0.0f, 180.0f), ImGuiChildFlags_Borders)) {
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(filtered.size()));
        const auto& sel = ctx.sim.selection();
        while (clipper.Step()) {
            for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
                const auto& o = dir[filtered[static_cast<std::size_t>(row)]];
                const bool is_sel = std::find(sel.begin(), sel.end(), o.id) != sel.end();
                char label[256];
                std::snprintf(label, sizeof(label), "#%-5u [%-9s] %s%s##row_%u", o.id.value,
                              kind_name(o.kind), o.name.empty() ? "(unnamed)" : o.name.c_str(),
                              (o.flags & sim::kHidden) ? " [hidden]" : "", o.id.value);
                if (ImGui::Selectable(label, is_sel)) {
                    if (ImGui::GetIO().KeyCtrl) {
                        auto next = sel;
                        if (auto it = std::find(next.begin(), next.end(), o.id); it != next.end()) {
                            next.erase(it);
                        } else {
                            next.push_back(o.id);
                        }
                        ctx.sim.set_selection(std::move(next));
                    } else {
                        select_single(ctx, o.id);
                    }
                }
                if (ImGui::IsItemHovered() && !o.prototype.empty()) {
                    ImGui::SetTooltip("%s", o.prototype.c_str());
                }
            }
        }
    }
    ImGui::EndChild();
}

void draw_command_bar(DebugContext& ctx) {
    if (ctx.sim.selection().empty()) {
        return;
    }
    if (!ImGui::CollapsingHeader("Command Bar", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    const std::string& current = ctx.sim.current_command();
    if (!current.empty()) {
        ImGui::Text("Picked: %s", current.c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton("Cancel")) {
            ctx.sim.drop_current_command();
        }
        ImGui::Text("Targets: %zu, %u draws", ctx.sim.targets().size(), ctx.gpu.stats().highlight_draws);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("The target highlight (D-131): objects near the view the picked command "
                              "accepts, as the server last answered, and the draws that tinted them.");
        }
    }
    const auto bar = ctx.sim.command_bar();
    if (bar.buttons.empty()) {
        ImGui::TextDisabled("(no command buttons)");
        return;
    }
    const float avail = ImGui::GetContentRegionAvail().x;
    float used = 0.0f;
    const float spacing = ImGui::GetStyle().ItemSpacing.x;
    for (std::size_t i = 0; i < bar.buttons.size(); ++i) {
        const auto& btn = bar.buttons[i];
        const bool picked = !current.empty() && sim::same_command_name(current, btn.name);
        const float w = ImGui::CalcTextSize(btn.name.c_str()).x + ImGui::GetStyle().FramePadding.x * 2.0f;
        if (i > 0 && used + spacing + w < avail) {
            ImGui::SameLine();
            used += spacing + w;
        } else {
            used = w;
        }
        ImGui::BeginDisabled(!btn.enabled);
        if (picked) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.25f, 0.55f, 0.85f, 1.0f));
        }
        if (ImGui::Button(btn.name.c_str())) {
            ctx.sim.press_command(btn);
        }
        if (picked) {
            ImGui::PopStyleColor();
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip("%s%s%s%s", btn.name.c_str(), btn.self_execute ? " [self-execute]" : "",
                              btn.enabled ? "" : " [disabled]", btn.possible ? "" : " [CheckPossible false]");
        }
    }
}

// What scripts keep for one owner (OEData), grouped by the part of the key before its first
// '.'. Server-only keys are not replicated, so they do not show here. False if it has nothing.
bool draw_script_data(DebugContext& ctx, sim::DataOwner owner, const char* title,
                      const sim::Snapshot* snapshot) {
    if (!snapshot || !snapshot->data) {
        return false;
    }
    const sim::DataView& data = *snapshot->data;
    const auto [first, last] = data.of(owner);
    if (first == last) {
        return false;
    }
    char header[96];
    std::snprintf(header, sizeof(header), "%s (%zu)###data_%d_%u", title,
                  static_cast<std::size_t>(last - first), static_cast<int>(owner.scope), owner.id);
    if (!ImGui::TreeNodeEx(header, ImGuiTreeNodeFlags_DefaultOpen)) {
        return true;
    }
    struct Row {
        std::string_view group, name;
        const sim::DataEntry* entry;
    };
    std::vector<Row> rows;
    rows.reserve(static_cast<std::size_t>(last - first));
    for (const sim::DataEntry* e = first; e != last; ++e) {
        const std::string_view key = data.key_name(e->key);
        const std::size_t dot = key.find('.');
        if (dot == std::string_view::npos) {
            rows.push_back({{}, key, e});
        } else {
            rows.push_back({key.substr(0, dot), key.substr(dot + 1), e});
        }
    }
    std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
        return a.group != b.group ? a.group < b.group : a.name < b.name;
    });
    std::string_view group;
    bool headed = false;
    for (const Row& row : rows) {
        if (!headed || row.group != group) {
            group = row.group;
            headed = true;
            if (group.empty()) {
                ImGui::TextDisabled("(no prefix)");
            } else {
                ImGui::TextDisabled("%.*s", static_cast<int>(group.size()), group.data());
            }
        }
        const sim::DataValue& value = row.entry->value;
        const std::string text = sim::data_text(value);
        ImGui::Text("  %.*s = %s", static_cast<int>(row.name.size()), row.name.data(), text.c_str());
        if (value.type == sim::DataType::Object && value.object) {
            ImGui::SameLine();
            const GameLink* game = ctx.sim.game();
            if (game && game->client().object(value.object)) {
                ImGui::PushID(static_cast<int>(row.entry->key));
                object_link_button(ctx, "Go", value.object);
                ImGui::PopID();
            } else {
                ImGui::TextDisabled("(gone)");
            }
        }
    }
    ImGui::TreePop();
    return true;
}

// The object's tags (OETags), by name.
void draw_tags(const sim::Snapshot* snapshot, sim::ObjectId id) {
    if (!snapshot || !snapshot->tags || !snapshot->data) {
        return;
    }
    const auto [first, last] = snapshot->tags->of(id);
    if (first == last) {
        return;
    }
    std::vector<std::string_view> names;
    for (const sim::TagEntry* e = first; e != last; ++e) {
        names.push_back(snapshot->data->key_name(e->tag));
    }
    std::sort(names.begin(), names.end());
    std::string line = "Tags: ";
    for (std::size_t i = 0; i < names.size(); ++i) {
        line += i == 0 ? "" : ", ";
        line += names[i];
    }
    ImGui::TextWrapped("%s", line.c_str());
}

// Script timers (OETimer): those of one object, or all with `object` 0. The server sends
// the first sim::kMaxTimerViewEntries.
void draw_timers(const sim::Snapshot* snapshot, sim::ObjectId object) {
    if (!snapshot || !snapshot->timers) {
        return;
    }
    const sim::TimerView& timers = *snapshot->timers;
    for (const sim::TimerEntry& t : timers.entries) {
        if (object && t.object != object) {
            continue;
        }
        const std::uint64_t ticks = t.paused ? t.due : (t.due > snapshot->tick ? t.due - snapshot->tick : 0);
        char every[32] = "";
        if (t.interval != 0) {
            std::snprintf(every, sizeof(every), ", every %.2f s",
                          static_cast<double>(static_cast<float>(t.interval) * timers.tick_seconds));
        }
        char on[24] = "";
        if (!object && t.object) {
            std::snprintf(on, sizeof(on), " on #%u", t.object.value);
        }
        ImGui::Text("Timer %u %s%s: %.2f s%s%s", t.id, t.callback.c_str(), on,
                    static_cast<double>(static_cast<float>(ticks) * timers.tick_seconds), every,
                    t.paused ? " (paused)" : "");
    }
    if (!object && timers.total > timers.entries.size()) {
        ImGui::TextDisabled("and %zu more", timers.total - timers.entries.size());
    }
}

// Script event subscriptions and recent events (OEEvent): those of one object, or all
// with `object` 0.
void draw_script_events(const sim::Snapshot* snapshot, sim::ObjectId object) {
    if (!snapshot || !snapshot->script_events) {
        return;
    }
    const sim::EventView& evs = *snapshot->script_events;
    for (const sim::EventSubEntry& s : evs.subscriptions) {
        if (object && s.filter_object != object) {
            continue;
        }
        char filter[64] = "";
        if (!object && s.filter_object) {
            std::snprintf(filter, sizeof(filter), " on #%u", s.filter_object.value);
        } else if (!s.filter_tag.empty()) {
            std::snprintf(filter, sizeof(filter), " [%s]", s.filter_tag.c_str());
        }
        ImGui::Text("Sub %u %s -> %s%s", s.id, s.event.c_str(), s.callback.c_str(), filter);
    }
    if (!object && evs.total_subscriptions > evs.subscriptions.size()) {
        ImGui::TextDisabled("and %zu more", evs.total_subscriptions - evs.subscriptions.size());
    }
    if (!object && !evs.recent.empty()) {
        ImGui::SeparatorText("Recent events");
        for (auto it = evs.recent.rbegin(); it != evs.recent.rend(); ++it) {
            const sim::RecentEventEntry& r = *it;
            char obj[24] = "";
            if (r.object) {
                std::snprintf(obj, sizeof(obj), " #%u", r.object.value);
            }
            if (!r.text.empty()) {
                ImGui::Text("[t%llu] %s%s (%d) \"%s\"", static_cast<unsigned long long>(r.tick),
                            r.event.c_str(), obj, r.user, r.text.c_str());
            } else {
                ImGui::Text("[t%llu] %s%s (%d)", static_cast<unsigned long long>(r.tick),
                            r.event.c_str(), obj, r.user);
            }
        }
    }
}

// Sim/Script data: what scripts keep for the whole game and for each player.
void draw_script_data_panel(DebugContext& ctx) {
    GameLink* game = ctx.sim.game();
    if (!game) {
        ImGui::TextDisabled("Simulation not running (start with --sim).");
        return;
    }
    const GameLink::View view = game->view();
    const sim::Snapshot* snapshot = view.latest.get();
    bool any = draw_script_data(ctx, sim::DataOwner::global(), "Global", snapshot);
    for (std::uint32_t n = 1; n <= sim::kMaxPlayerId; ++n) {
        char title[32];
        std::snprintf(title, sizeof(title), "Player %u%s", n,
                      game->client().player() == sim::PlayerId{n} ? " (this one)" : "");
        any = draw_script_data(ctx, sim::DataOwner::player(sim::PlayerId{n}), title, snapshot) || any;
    }
    if (!any) {
        ImGui::TextDisabled("Nothing stored (server-only keys do not show).");
    }
    if (snapshot && snapshot->timers && snapshot->timers->total > 0) {
        ImGui::SeparatorText("Timers");
        draw_timers(snapshot, sim::kNoObject);
    }
    if (snapshot && snapshot->script_events &&
        (snapshot->script_events->total_subscriptions > 0 || !snapshot->script_events->recent.empty())) {
        ImGui::SeparatorText("Events");
        draw_script_events(snapshot, sim::kNoObject);
    }
}

void draw_object_inspector(DebugContext& ctx, sim::ObjectId id, const sim::Snapshot* snapshot,
                           const SimView::ObjectDetails* det, bool default_open) {
    const sim::ObjectState* snap = snapshot ? snapshot->find(id) : nullptr;
    const SimView::UnitInfo* uinfo = ctx.sim.unit(id);
    const std::string& name = (det && !det->name.empty()) ? det->name
                              : (uinfo ? uinfo->name : std::string{});
    const char* kind = det ? kind_name(det->kind) : (uinfo && uinfo->vehicle ? "Vehicle" : "Object");

    char header[200];
    std::snprintf(header, sizeof(header), "#%u %s [%s]###obj_%u", id.value,
                  name.empty() ? "(unnamed)" : name.c_str(), kind, id.value);
    const ImGuiTreeNodeFlags hflags = default_open ? ImGuiTreeNodeFlags_DefaultOpen : 0;
    if (!ImGui::CollapsingHeader(header, hflags)) {
        return;
    }
    ImGui::PushID(static_cast<int>(id.value));

    const std::string& proto = (det && !det->prototype.empty()) ? det->prototype
                               : (uinfo ? uinfo->prototype : std::string{});
    ImGui::Text("ID: %u  |  Kind: %s", id.value, kind);
    ImGui::Text("Name: %s", name.empty() ? "(none)" : name.c_str());
    ImGui::TextWrapped("Prototype: %s", proto.empty() ? "(none)" : proto.c_str());
    if (det) {
        ImGui::Text("Owner: %u  |  UserData: %d", det->owner.value, det->user_data);
    }

    const Vec3 pos = snap ? snap->position : (det ? det->position : Vec3{});
    const float heading = snap ? snap->heading : (det ? det->heading : 0.0f);
    const float speed = snap ? snap->speed : (det ? det->speed : 0.0f);
    const Mat3& rot = snap ? snap->rotation : (det ? det->rotation : Mat3{});
    const std::uint32_t flags = snap ? snap->flags : (det ? det->flags : 0u);

    ImGui::SeparatorText("Transform");
    ImGui::Text("Pos: (%.1f, %.1f, %.1f)", pos.x, pos.y, pos.z);
    ImGui::SameLine();
    if (ImGui::SmallButton("Center Cam")) {
        ctx.scene.camera.pivot = pos;
    }
    const float deg = heading * (180.0f / std::numbers::pi_v<float>);
    ImGui::Text("Heading: %.1f deg (%.3f rad)  |  Speed: %.1f", deg, heading, speed);
    if (ImGui::TreeNode("Rotation matrix")) {
        ImGui::Text("[%.3f, %.3f, %.3f]", rot.m[0][0], rot.m[0][1], rot.m[0][2]);
        ImGui::Text("[%.3f, %.3f, %.3f]", rot.m[1][0], rot.m[1][1], rot.m[1][2]);
        ImGui::Text("[%.3f, %.3f, %.3f]", rot.m[2][0], rot.m[2][1], rot.m[2][2]);
        ImGui::TreePop();
    }

    ImGui::SeparatorText("Health, Fire & Flags");
    const float health_norm = snap ? snap->health : 1.0f;
    ImGui::ProgressBar(health_norm, ImVec2(-1.0f, 0.0f));
    if (det && det->has_person) {
        const auto& p = det->person;
        ImGui::Text("Person: %s | Health: %.0f/%.0f | Life: %.0f/%.0f", role_name(p.role), p.health,
                    p.max_health, p.life, p.max_life);
        ImGui::Text("State: %s%s%s%s%s%s (reason: %.*s)", p.dead ? "DEAD " : "",
                    p.injured ? "INJURED " : "", p.stable ? "STABLE " : "", p.classified ? "TRIAGED " : "",
                    p.arrested ? "ARRESTED " : "", p.fleeing ? "FLEEING " : "",
                    static_cast<int>(sim::injury_reason_name(p.reason).size()),
                    sim::injury_reason_name(p.reason).data());
        if (p.contamination != 0) {
            ImGui::Text("Contamination:%s%s%s", (p.contamination & sim::kContamAtomic) ? " Atomic" : "",
                        (p.contamination & sim::kContamChemical) ? " Chemical" : "",
                        (p.contamination & sim::kContamBiological) ? " Biological" : "");
        }
    }
    if (det && det->max_energy > 0.0f) {
        ImGui::Text("Energy: %.0f / %.0f", det->energy, det->max_energy);
    }
    if (snapshot) {
        int fires = 0;
        for (const auto& fe : snapshot->fire_emitters) {
            if (fe.object == id) {
                ++fires;
            }
        }
        const auto bit = std::lower_bound(snapshot->burn_amounts.begin(), snapshot->burn_amounts.end(), id,
                                          [](const sim::BurnAmount& b, sim::ObjectId target) {
                                              return b.object < target;
                                          });
        const float burn = (bit != snapshot->burn_amounts.end() && bit->object == id) ? bit->amount : 0.0f;
        const char* bstatus = (bit != snapshot->burn_amounts.end() && bit->object == id)
                                  ? burn_status_name(bit->status)
                                  : "Normal";
        if (fires > 0 || burn > 0.0f) {
            ImGui::Text("Fire: %d active | Burn: %.0f%% (%s)", fires, burn * 100.0f, bstatus);
        }
    }
    draw_flags_summary(flags);

    if (det && det->has_mover) {
        ImGui::SeparatorText("Action Queue & Route");
        ImGui::Text("Route: %u / %u waypoints  |  Actions: %zu", det->route_next, det->route_size,
                    det->actions.size());
        for (std::size_t i = 0; i < det->actions.size(); ++i) {
            const auto& a = det->actions[i];
            ImGui::Text("  [%zu] %s (started=%d, phase=%u)", i, action_type_name(a.type),
                        a.started ? 1 : 0, a.phase);
            if (!a.command.empty()) {
                ImGui::SameLine();
                ImGui::Text("cmd=%s", a.command.c_str());
            }
            if (a.other) {
                ImGui::SameLine();
                ImGui::Text("other=#%u", a.other.value);
            }
        }
    }

    if (det && (det->has_mover || det->has_person || det->has_unit_proto)) {
        ImGui::SeparatorText("Carried / Seated & Prototype");
        if (det->has_mover) {
            if (det->max_passengers > 0 || !det->passengers.empty()) {
                ImGui::Text("Passengers: %zu / %u", det->passengers.size(), det->max_passengers);
                for (sim::ObjectId pid : det->passengers) {
                    object_link_button(ctx, "Passenger", pid);
                }
            }
            if (det->max_transports > 0 || !det->transports.empty()) {
                ImGui::Text("Transports: %zu / %u", det->transports.size(), det->max_transports);
                for (sim::ObjectId tid : det->transports) {
                    object_link_button(ctx, "Transport", tid);
                }
            }
            object_link_button(ctx, "Enclosed", det->enclosed_person);
            object_link_button(ctx, "InVehicle", det->vehicle);
            object_link_button(ctx, "InHouse", det->house);
            object_link_button(ctx, "Linked", det->linked);
            object_link_button(ctx, "Pulling", det->pulling);
            object_link_button(ctx, "LoadedOn", det->loaded_on);
            for (sim::ObjectId cid : det->carried_objects) {
                object_link_button(ctx, "CarriedObj", cid);
            }
            for (sim::ObjectId wid : det->waggons) {
                object_link_button(ctx, "Waggon", wid);
            }
        }
        if (det->has_person) {
            object_link_button(ctx, "Carrying", det->person.carrying);
            object_link_button(ctx, "CarriedBy", det->person.carried_by);
            object_link_button(ctx, "Leading", det->person.leading);
            object_link_button(ctx, "LedBy", det->person.led_by);
            object_link_button(ctx, "Healer", det->person.healer);
        }
        if (det->has_unit_proto) {
            ImGui::Text("Proto: type=%d seats=%d/%d doors=%u (eq=%u per=%u spec=%u) conn=%u%s",
                        det->unit_type, det->proto_passengers, det->proto_transports, det->door_count,
                        det->equip_doors, det->person_doors, det->special_doors, det->connector_count,
                        det->hydrant ? " [Hydrant]" : "");
        }
    }

    draw_tags(snapshot, id);
    draw_timers(snapshot, id);
    draw_script_events(snapshot, id);
    draw_script_data(ctx, sim::DataOwner::of(id), "Script data", snapshot);

    if (det && !det->raw_commands.empty()) {
        char cmd_hdr[64];
        std::snprintf(cmd_hdr, sizeof(cmd_hdr), "Assigned Commands (%zu)", det->raw_commands.size());
        if (ImGui::TreeNode(cmd_hdr)) {
            for (const auto& c : det->raw_commands) {
                ImGui::Text("  %s%s", c.name.c_str(), c.enabled ? "" : " [disabled]");
            }
            ImGui::TreePop();
        }
    }

    ImGui::SeparatorText("Debug Actions (via sim commands)");
    GameLink* game = ctx.sim.game();
    if (det && det->has_person) {
        const auto& p = det->person;
        ImGui::BeginDisabled(p.dead);
        if (ImGui::SmallButton("Heal")) {
            if (p.injured) {
                game->submit(sim::cmd::SetPersonValue{id, sim::PersonValue::Life, p.max_life});
            } else {
                game->submit(sim::cmd::SetPersonValue{id, sim::PersonValue::Health, p.max_health});
            }
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Kill")) {
            game->submit(sim::cmd::KillPerson{id, sim::InjuryReason::Unknown});
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
    }
    if (ImGui::SmallButton("Teleport to Cam")) {
        Vec3 p = ctx.scene.camera.pivot;
        p.z = game->ground_height(p.x, p.y);
        game->submit(sim::cmd::SetPosition{id, p});
    }
    if (ImGui::SmallButton("Ignite")) {
        game->submit(sim::cmd::Ignite{id, sim::kNoFire, 0.0f});
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Extinguish")) {
        game->submit(sim::cmd::StopBurning{id, sim::kNoFire});
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Clear Actions")) {
        game->submit(sim::cmd::ClearActions{id});
        game->submit(sim::cmd::StopMovement{id});
    }
    if (ImGui::SmallButton((flags & sim::kHidden) ? "Unhide" : "Hide")) {
        game->submit(sim::cmd::SetHidden{id, !(flags & sim::kHidden)});
    }
    ImGui::SameLine();
    if (ImGui::SmallButton((flags & sim::kCommandable) ? "Uncommandable" : "Commandable")) {
        game->submit(sim::cmd::SetCommandable{id, !(flags & sim::kCommandable)});
    }

    if (ImGui::TreeNode("Teleport XYZ / Heading")) {
        static sim::ObjectId edit_id;
        static float edit_pos[3] = {0.0f, 0.0f, 0.0f};
        static float edit_deg = 0.0f;
        if (edit_id != id) {
            edit_id = id;
            edit_pos[0] = pos.x;
            edit_pos[1] = pos.y;
            edit_pos[2] = pos.z;
            edit_deg = deg;
        }
        ImGui::InputFloat3("XYZ", edit_pos);
        if (ImGui::SmallButton("Apply Pos")) {
            game->submit(sim::cmd::SetPosition{id, Vec3{edit_pos[0], edit_pos[1], edit_pos[2]}});
        }
        ImGui::SliderFloat("Heading (deg)", &edit_deg, -180.0f, 180.0f, "%.1f");
        if (ImGui::SmallButton("Apply Heading")) {
            game->submit(sim::cmd::SetHeading{id, edit_deg * (std::numbers::pi_v<float> / 180.0f)});
        }
        ImGui::TreePop();
    }

    ImGui::PopID();
}

void draw_selection_panel(DebugContext& ctx) {
    GameLink* game = ctx.sim.game();
    if (!game) {
        ImGui::TextDisabled("Simulation not running (start with --sim).");
        return;
    }

    const GameLink::View view = game->view();
    const sim::Snapshot* snapshot = view.latest.get();
    ctx.sim.request_selection_details(ImGui::GetTime());

    const auto& sel = ctx.sim.selection();
    ImGui::Text("Selection: %zu", sel.size());
    ImGui::SameLine();
    if (ImGui::SmallButton("Clear")) {
        ctx.sim.set_selection({});
        game->watch(sim::kNoObject);
    }
    if (const sim::ObjectId hov = ctx.sim.hovered()) {
        const SimView::UnitInfo* u = ctx.sim.unit(hov);
        ImGui::SameLine();
        ImGui::TextDisabled("| Hovered: #%u%s%s", hov.value,
                            (u && !u->name.empty()) ? " " : "",
                            (u && !u->name.empty()) ? u->name.c_str() : "");
    }

    draw_object_directory(ctx);
    draw_command_bar(ctx);

    const auto details = ctx.sim.selection_details();
    const bool single = sel.size() == 1;
    for (sim::ObjectId id : sel) {
        const SimView::ObjectDetails* det = nullptr;
        for (const auto& d : details) {
            if (d.id == id) {
                det = &d;
                break;
            }
        }
        draw_object_inspector(ctx, id, snapshot, det, single);
    }
}

} // namespace

void add_selection_panels(DebugHud& hud) {
    hud.add_panel("Sim/Selection", draw_selection_panel, false);
    hud.add_panel("Sim/Script data", draw_script_data_panel, false);
}

} // namespace oe::viewer

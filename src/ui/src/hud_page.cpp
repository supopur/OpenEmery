#include "oe/ui/hud_page.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace oe::ui {
namespace {

constexpr std::size_t kCommandCells = 20;
constexpr const char* kCivilian = "mod:UI/Game/InfoBar/icon_civil_on.dds";
constexpr const char* kServiceKeys[] = {"fire", "police", "medic", "tec"};
constexpr const char* kLiveries[] = {"livery_fire.png", "livery_police.png", "livery_medic.png", "livery_tec.png"};
constexpr const char* kServiceNames[] = {"Fire", "Police", "Ambulance", "Technical"};

const char* patient(const std::optional<HudData::Casualty>& c) {
    return !c ? "" : c->vehicle ? "vehicle" : c->dead ? "dead" : c->dying ? "dying" : c->by_ambulance ? "both" : "helicopter";
}
const std::string& either(const std::string& a, const std::string& b) {
    return a.empty() ? b : a;
}

} // namespace

std::string page_thousands(std::int64_t v) {
    std::string out = std::to_string(v);
    for (std::size_t i = out.size(); i > (v < 0 ? 4u : 3u);) {
        i -= 3;
        out.insert(i, " ");
    }
    return out;
}
std::string page_clock(double seconds) {
    const auto m = static_cast<long long>(std::max(0.0, seconds)) / 60;
    char text[32];
    std::snprintf(text, sizeof text, "%02lld:%02lld", (m / 60) % 24, m % 60);
    return text;
}
std::string page_time_left(double seconds) {
    const auto s = static_cast<long long>(std::max(0.0, seconds));
    char text[48];
    if (s >= 3600) {
        std::snprintf(text, sizeof text, "%lld:%02lld:%02lld", s / 3600, (s / 60) % 60, s % 60);
    } else {
        std::snprintf(text, sizeof text, "%lld:%02lld", s / 60, s % 60);
    }
    return text;
}
std::int32_t page_percent(float health) {
    // One percent is left as long as there is any life.
    return static_cast<std::int32_t>(std::ceil(std::clamp(health, 0.0f, 1.0f) * 100));
}

float HudPage::navigator_width(const model::InterfaceParts& parts, bool tight) {
    using P = model::InterfacePart;
    float width = 0;
    if (parts.shown(P::Fire) || parts.shown(P::Police) || parts.shown(P::Ambulance) || parts.shown(P::Technical)) {
        width += tight ? 60 : 120;
    }
    if (parts.groups > 0 || parts.shown(P::Speed) || parts.shown(P::Stats)) {
        width += 240;
    }
    if (parts.shown(P::Commands)) {
        width += 300;
    }
    return width > 0 ? width + 4 : 0;
}

const std::vector<model::UiRow>& HudPage::rows(const HudData& data, const State& state) {
    rows_.begin();
    add_rows(rows_, data, state);
    return rows_.finish();
}

void HudPage::add_rows(PageRows& rows, const HudData& data, const State& state) {
    if (data.equipment.empty() || data.selection_key != selection_) {
        equipment_open_ = false;
    }
    selection_ = data.selection_key;
    const bool selected = data.selection.has_value();
    const auto& s = data.selection;
    const auto service = s ? static_cast<std::size_t>(s->service) : model::kServiceCount;
    const float v = data.game_speed;
    const bool many = data.selected_count > 1;
    using Part = model::InterfacePart;
    const float nav_width = navigator_width(data.parts, tight(state.width));
    rows.add("", 0)
        .flag("nav", !data.navigator_hidden && nav_width > 0)
        .number("nav_width", static_cast<std::int32_t>(nav_width))
        .number("nav_tab", static_cast<std::int32_t>(std::max(0.0f, nav_width - 60)))
        .flag("info", shows_unit(data))
        .flag("show_messages", data.parts.shown(Part::Messages))
        .flag("show_groups", data.parts.groups > 0)
        .number("group_rows", (std::min<int>(data.parts.groups, static_cast<int>(data.groups.size())) + 2) / 3)
        .flag("show_speed", data.parts.shown(Part::Speed))
        .flag("show_stats", data.parts.shown(Part::Stats))
        .flag("show_commands", data.parts.shown(Part::Commands))
        .flag("services_drawn", data.services_rendered)
        .flag("nav_open", state.navigator_open)
        .flag("info_open", state.infobar_open)
        .flag("tight", tight(state.width))
        .number("speed", v <= 0 ? 0 : v < 1.5f ? 1 : v < 3 ? 2 : 4)
        .text("money", page_thousands(data.money))
        .flag("money_long", data.money >= 1000000 || data.money <= -100000)
        .flag("money_blink", state.money_flash)
        .text("time", page_clock(data.time_of_day_seconds))
        .number("injured", data.injured)
        .flag("countdown", data.countdown_seconds.has_value())
        .text("score", data.countdown_seconds ? page_time_left(*data.countdown_seconds)
                       : data.score           ? page_thousands(*data.score)
                                              : std::string())
        .flag("score_blink", state.score_flash)
        .number("selected", selected ? std::max(1, data.selected_count) : 0)
        .flag("dark_title", s && !many &&
                                (s->livery.empty() ? s->service == model::Service::Ambulance : s->livery_light))
        .text("title", !selected ? "" : many ? page_thousands(data.selected_count) + " selected" : s->title)
        .text("action", s ? std::string_view(s->action) : std::string_view());
    rows.add("", 1)
        .text("portrait", s ? std::string_view(s->portrait) : std::string_view())
        .flag("drawn", s && s->rendered)
        .flag("vehicle", s && s->vehicle)
        .text("livery", !s || many ? std::string_view()
                        : s->livery.empty() ? service < model::kServiceCount ? std::string_view(kLiveries[service]) : std::string_view()
                                            : std::string_view(s->livery))
        .text("contamination", s ? std::string_view(s->contamination) : std::string_view())
        .number("health", s ? page_percent(s->health) : 0)
        .text("patient", patient(data.casualty))
        .number("patient_health", data.casualty ? page_percent(data.casualty->health) : 0);

    for (std::size_t i = 0; i < model::kServiceCount; ++i) {
        if (!data.parts.shown(static_cast<Part>(i))) {
            continue;
        }
        rows.add("services", static_cast<std::int32_t>(i))
            .text("css", kServiceKeys[i])
            .text("name", kServiceNames[i])
            .text("picture", data.service_pictures[i])
            .flag("on", static_cast<std::size_t>(state.service) == i)
            .flag("enabled", data.service_enabled[i] && !data.navigator_disabled)
            .flag("blink", data.service_blink[i]);
    }
    for (std::size_t i = 0; i < std::min<std::size_t>(data.groups.size(), data.parts.groups); ++i) {
        const HudData::Group& g = data.groups[i];
        rows.add("groups", static_cast<std::int32_t>(i + 1))
            .number("count", g.count)
            .flag("on", g.selected)
            .flag("fire", g.services[0])
            .flag("police", g.services[1])
            .flag("medic", g.services[2])
            .flag("tec", g.services[3]);
    }
    // Always every cell, so a new selection changes pictures and makes no elements. With equipment the first
    // cell is the Equip button, which switches the others to the equipment.
    const std::size_t first = data.equipment.empty() ? 0 : 1;
    const std::vector<HudData::Command>& list = equipment_open_ ? data.equipment : data.commands;
    for (std::size_t i = 0; i < kCommandCells; ++i) {
        const bool equip = first == 1 && i == 0;
        const HudData::Command* c = !equip && i - first < list.size() ? &list[i - first] : nullptr;
        const bool used = !data.action_hidden && (equip || c);
        auto f = rows.add("commands", static_cast<std::int32_t>(i));
        f.flag("used", used);
        const auto& images = c ? c->images : data.equip_images;
        const bool off = c && (!c->enabled || !c->possible), on = c ? c->current : equip && equipment_open_;
        const std::string& normal = images[0];
        const auto shown = [&](const std::string& path) { return used ? std::string_view(path) : std::string_view(); };
        f.text("picture", shown(off ? either(images[3], normal) : on ? either(images[2], normal) : normal));
        f.text("over", shown(either(images[1], normal)));
        f.text("down", shown(either(images[2], normal)));
        f.text("name", c ? std::string_view(strings_.text(c->tooltip)) : std::string_view(equip ? "Equipment" : ""));
        f.flag("off", off).flag("on", on).flag("blink", used && (c ? c->blink : data.equip_blink));
    }
    const auto seats = [&](const char* table, const std::vector<HudData::Seat>& from) {
        for (std::size_t i = 0; i < from.size(); ++i) {
            const HudData::Seat& p = from[i];
            rows.add(table, static_cast<std::int32_t>(i))
                .number("person", static_cast<std::int32_t>(p.person))
                .text("picture", !p.person ? "" : p.images[0].empty() ? kCivilian : std::string_view(p.images[0]))
                .text("name", p.name)
                .flag("drawn", p.rendered)
                .number("health", page_percent(p.health));
        }
    };
    if (!many) {
        seats("crew", data.passengers);
        seats("patients", data.transports);
    } else {
        for (std::size_t i = 0; i < data.types.size(); ++i) {
            rows.add("types", static_cast<std::int32_t>(i))
                .text("picture", data.types[i].picture)
                .flag("drawn", data.types[i].rendered)
                .flag("vehicle", data.types[i].vehicle)
                .number("count", data.types[i].count);
        }
    }
}

void HudPage::act(const std::string& name, std::span<const model::UiField> arguments, bool ctrl, const HudData& data,
                  HudEvents& out, Clicks& clicks) {
    if (arguments.empty()) {
        return;
    }
    const model::UiField& a = arguments.front();
    if (name == "fold") {
        clicks.fold_navigator = a.text == "nav";
        clicks.fold_infobar = a.text == "info";
        return;
    }
    // A page's whole number may arrive as either kind.
    const int i = a.type == model::UiValueType::Float ? static_cast<int>(a.number) : a.integer;
    const auto at = static_cast<std::size_t>(i);
    if (i < 0) {
        return;
    }
    if (name == "crew") {
        const auto here = [&](const HudData::Seat& p) { return p.person == static_cast<std::uint32_t>(i); };
        if (i > 0 && !data.info_disabled &&
            std::any_of(data.passengers.begin(), data.passengers.end(), here)) {
            out.disembark = static_cast<std::uint32_t>(i);
        }
        return;
    }
    if (name == "pick") {
        if (at < data.types.size()) {
            clicks.pick_type = i;
        }
        return;
    }
    if (data.navigator_disabled) {
        return;
    }
    if (name == "service" && at < model::kServiceCount && data.service_enabled[at]) {
        clicks.service = static_cast<model::Service>(i);
    } else if (name == "group" && i >= 1 && at <= data.groups.size()) {
        (ctrl ? out.assign_group : out.select_group) = i;
    } else if (name == "speed" && i <= 4) {
        out.set_speed = static_cast<float>(i);
    } else if (name == "command") {
        const std::size_t first = data.equipment.empty() ? 0 : 1;
        if (first == 1 && at == 0) {
            equipment_open_ = !equipment_open_;
            return;
        }
        const auto& list = equipment_open_ ? data.equipment : data.commands;
        if (at - first < list.size() && list[at - first].enabled) { // not possible: the game says why
            (equipment_open_ ? out.equipment : out.command) = static_cast<int>(at - first);
        }
    }
}

} // namespace oe::ui

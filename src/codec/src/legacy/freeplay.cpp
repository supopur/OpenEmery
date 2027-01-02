#include "oe/codec/legacy/freeplay.hpp"

#include "oe/codec/legacy/xml.hpp"

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <string>
#include <string_view>

namespace oe::codec::legacy {
namespace {

std::optional<float> child_float(const model::PropertyNode& parent, std::string_view name) {
    if (const auto* n = parent.child(name)) {
        return n->get_float("value");
    }
    return std::nullopt;
}

std::optional<std::int32_t> child_int(const model::PropertyNode& parent, std::string_view name) {
    if (const auto* n = parent.child(name)) {
        return n->get_int("value");
    }
    return std::nullopt;
}

std::optional<std::string> child_string(const model::PropertyNode& parent, std::string_view name) {
    if (const auto* n = parent.child(name)) {
        if (const auto v = n->get_string("value")) {
            return *v;
        }
    }
    return std::nullopt;
}

float parse_hhmm_seconds(std::string_view s) {
    const auto colon = s.find(':');
    if (colon == std::string_view::npos) {
        return 7.5f * 3600.0f;
    }
    int hh = 0;
    int mm = 0;
    auto [p1, ec1] = std::from_chars(s.data(), s.data() + colon, hh);
    auto [p2, ec2] = std::from_chars(s.data() + colon + 1, s.data() + s.size(), mm);
    if (ec1 != std::errc{} || ec2 != std::errc{}) {
        return 7.5f * 3600.0f;
    }
    hh = ((hh % 24) + 24) % 24;
    mm = ((mm % 60) + 60) % 60;
    return static_cast<float>(hh * 3600 + mm * 60);
}

void read_rating(const model::PropertyNode& node, model::FreeplayRating& out) {
    if (auto v = child_float(node, "UpperLimitEasy")) out.upper_limit_easy = *v;
    if (auto v = child_float(node, "UpperLimitMedium")) out.upper_limit_medium = *v;
    if (auto v = child_float(node, "UpperLimitHard")) out.upper_limit_hard = *v;
    if (auto v = child_float(node, "ChallengeAbortRatingDifference")) out.challenge_abort_rating_difference = *v;
    if (auto v = child_float(node, "TimeFactor")) out.time_factor = *v;
    for (const auto& c : node.children) {
        if (c.name != "Factor") continue;
        const auto fname = c.get_string("name");
        const auto fval = c.get_float("value");
        if (!fname || !fval) continue;
        if (*fname == "Burning Houses") out.weights.burning_houses = *fval;
        else if (*fname == "Burning Objects") out.weights.burning_objects = *fval;
        else if (*fname == "Gangsters") out.weights.gangsters = *fval;
        else if (*fname == "Injured Persons") out.weights.injured_persons = *fval;
        else if (*fname == "Dead Persons") out.weights.dead_persons = *fval;
        else if (*fname == "Contaminated Persons") out.weights.contaminated_persons = *fval;
    }
}

void read_cleanup(const model::PropertyNode& node, model::FreeplayCleanup& out) {
    if (const auto* w = node.child("wait")) {
        if (auto v = w->get_float("min")) out.wait_min = *v;
        if (auto v = w->get_float("max")) out.wait_max = *v;
    }
    if (const auto* t = node.child("choppedtree")) {
        if (auto v = t->get_float("safetyradius_nopeople")) out.chopped_tree_no_people = *v;
        if (auto v = t->get_float("safetyradius_nofire")) out.chopped_tree_no_fire = *v;
    }
    if (const auto* k = node.child("killedperson")) {
        if (auto v = k->get_float("safetyradius")) out.killed_person_radius = *v;
    }
    if (const auto* d = node.child("deleteobject")) {
        if (auto v = d->get_float("safetyradius")) out.delete_object_radius = *v;
    }
    if (const auto* w = node.child("deletewreck")) {
        if (auto v = w->get_float("safetyradius")) out.delete_wreck_radius = *v;
    }
}

std::string lower_ascii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

void read_timezones(const model::PropertyNode& node, std::vector<model::FreeplayTimezone>& out) {
    for (const auto& zone : node.children) {
        const auto start = zone.get_string("starttime");
        if (zone.name != "timezone" || !start) continue;
        model::FreeplayTimezone t;
        t.start_seconds = parse_hhmm_seconds(*start);
        for (const auto& c : zone.children) {
            if (const auto factor = c.get_float("factor")) {
                t.factors[lower_ascii(c.name)] = std::max(0.0f, *factor);
            }
        }
        out.push_back(std::move(t));
    }
    std::stable_sort(out.begin(), out.end(),
                     [](const auto& a, const auto& b) { return a.start_seconds < b.start_seconds; });
}

// "RRGGBB".
void parse_color(std::string_view hex, model::FreeplayWeather& w) {
    std::uint32_t rgb = 0;
    const auto [end, error] = std::from_chars(hex.data(), hex.data() + hex.size(), rgb, 16);
    if (error != std::errc{} || end != hex.data() + hex.size() || hex.size() != 6) return;
    w.fog_red = static_cast<float>((rgb >> 16) & 0xFF) / 255.0f;
    w.fog_green = static_cast<float>((rgb >> 8) & 0xFF) / 255.0f;
    w.fog_blue = static_cast<float>(rgb & 0xFF) / 255.0f;
}

void read_climate(const model::PropertyNode& node, std::vector<model::FreeplayWeather>& out) {
    for (const auto& state : node.children) {
        const auto name = state.get_string("name");
        if (state.name != "weather" || !name || name->empty()) continue;
        model::FreeplayWeather w;
        w.name = *name;
        if (auto v = state.get_float("changeduration")) w.change_seconds = std::max(0.0f, *v);
        if (auto v = state.get_float("minduration")) w.min_seconds = std::max(1.0f, *v);
        w.max_seconds = std::max(w.min_seconds, state.get_float("maxduration").value_or(w.max_seconds));
        if (const auto* fog = state.child("fog")) {
            if (auto v = fog->get_float("intensity")) w.fog = *v;
            if (const auto color = fog->get_string("color")) parse_color(*color, w);
        }
        if (const auto* rain = state.child("rain")) {
            if (auto v = rain->get_float("intensity")) w.rain = *v;
        }
        if (const auto* snow = state.child("snow")) {
            w.snow = snow->get_float("intensity");
        }
        if (const auto* storm = state.child("storm")) {
            if (auto v = storm->get_float("intensity")) w.storm = *v;
            if (auto v = storm->get_float("speed")) w.storm_speed = *v;
        }
        if (const auto* flash = state.child("flash")) {
            if (auto v = flash->get_float("frequencyfactor")) w.flash = *v;
        }
        if (const auto* sound = state.child("sound")) {
            w.sound = sound->get_string("name").value_or("");
        }
        if (const auto* sound2 = state.child("sound2")) {
            w.sound2 = sound2->get_string("name").value_or("");
        }
        for (const auto& c : state.children) {
            const auto next = c.get_string("state");
            if (c.name != "transition" || !next) continue;
            w.next.push_back({*next, std::max(0.0f, c.get_float("weight").value_or(1.0f))});
        }
        out.push_back(std::move(w));
    }
}

model::FreeplayEventDef read_event(const model::PropertyNode& node) {
    model::FreeplayEventDef ev;
    ev.name = node.name;
    bool has_worth = false;
    std::int32_t resolve_value = 0;
    for (const auto& c : node.children) {
        const auto val = c.get_string("value");
        if (!val) continue;
        if (c.name == "Enabled") {
            ev.enabled = c.get_int("value").value_or(0) != 0;
        } else if (c.name == "AverageFrequency") {
            ev.average_frequency = c.get_float("value").value_or(0.0f);
        } else if (c.name == "Worth") {
            ev.worth = c.get_int("value").value_or(0);
            has_worth = true;
        } else if (c.name == "ResolveValue") {
            resolve_value = c.get_int("value").value_or(0);
        } else if (c.name == "SupervisorStart") {
            ev.supervisor_start = *val;
        } else if (c.name == "SupervisorFinish") {
            ev.supervisor_finish = *val;
        } else if (c.name == "MinDurationBetweenEventsOffset") {
            ev.min_duration_offset = c.get_float("value").value_or(0.0f);
        } else {
            ev.params[c.name] = *val;
        }
    }
    if (!has_worth && resolve_value != 0) {
        ev.worth = resolve_value;
    }
    return ev;
}

} // namespace

Result<model::FreeplayParams> read_freeplay_params(ByteView data) {
    // Comments end at the first "-->", as in the original's reader: BFERF and KH comment out
    // <EFPBomber> line by line ("<!--<EFPBomber> <!-- ... -->", "<!--<Enabled .../>", ...), which
    // a reader counting "<!--" as nesting gets wrong (it swallowed real tags, 2026-12-17). A
    // stray "</EFPBomber>" left behind is dropped by read_legacy_xml.
    auto doc = read_legacy_xml(data);
    if (!doc) {
        return doc.error();
    }
    const auto* root = doc->root.child("freeplayparameters");
    if (!root) {
        return make_error("missing <freeplayparameters> element");
    }

    model::FreeplayParams out;
    if (auto v = child_float(*root, "MinDurationBetweenEvents")) out.min_duration_between_events = *v;
    if (auto v = child_float(*root, "MaxIdleDuration")) out.max_idle_duration = *v;
    if (auto v = child_int(*root, "Seed")) out.seed = static_cast<std::uint32_t>(std::max<std::int32_t>(0, *v));
    if (auto v = child_float(*root, "BuyFactor")) out.buy_factor = *v;
    if (auto v = child_float(*root, "SellFactor")) out.sell_factor = *v;
    if (auto v = child_float(*root, "GlobalEventFrequencyFactor")) out.global_event_frequency_factor = *v;
    if (auto v = child_float(*root, "TimeSpeedFactor")) out.time_speed_factor = *v;
    if (auto v = child_int(*root, "StartBudget")) out.start_budget = *v;
    if (auto v = child_int(*root, "MaxBudget")) out.max_budget = *v;
    if (auto v = child_int(*root, "Earnings")) out.earnings = *v;
    if (auto v = child_float(*root, "SquadPriceGrowth")) out.squad_price_growth = *v;
    if (auto v = child_int(*root, "MaxParkingSpace")) out.max_parking_space = *v;
    if (auto v = child_float(*root, "InitialEventFrequencyBoost")) out.initial_event_frequency_boost = *v;
    if (auto v = child_float(*root, "InitialEventWaitDuration")) out.initial_event_wait_duration = *v;
    if (auto v = child_string(*root, "starttime")) out.start_time_seconds = parse_hhmm_seconds(*v);
    if (auto v = child_float(*root, "InitialScorePerMinute")) out.initial_score_per_minute = *v;
    if (auto v = child_float(*root, "ContaminationRange")) out.contamination_range = *v;
    if (auto v = child_float(*root, "TrainCycle")) out.train_cycle = *v;
    if (auto v = child_int(*root, "InjuredSavedReward")) out.injured_saved_reward = *v;
    for (const auto& child : root->children) {
        if (child.name.size() > 5 && child.name.starts_with("Score")) {
            if (const auto v = child.get_int("value")) {
                out.event_scores[child.name.substr(5)] = *v;
            }
        }
    }

    if (const auto* climate = root->child("climate")) {
        if (const auto init = climate->get_string("initial")) {
            out.initial_weather = *init;
        }
        read_climate(*climate, out.climate);
    }
    if (const auto* timezones = root->child("timezones")) {
        read_timezones(*timezones, out.timezones);
    }
    if (const auto* rating = root->child("Rating")) {
        read_rating(*rating, out.rating);
    }
    if (const auto* cleanup = root->child("cleanup")) {
        read_cleanup(*cleanup, out.cleanup);
    }
    if (const auto* events = root->child("events")) {
        for (const auto& ev : events->children) {
            if (ev.name.rfind("EFP", 0) == 0) {
                out.events.push_back(read_event(ev));
            }
        }
    }
    return out;
}

Result<std::vector<model::FreeplayBaseVehicle>> read_freeplay_base(ByteView data) {
    auto doc = read_legacy_xml(data);
    if (!doc) {
        return doc.error();
    }
    const auto* root = doc->root.child("freeplaybase");
    if (!root) {
        return make_error("missing <freeplaybase> element");
    }
    std::vector<model::FreeplayBaseVehicle> out;
    for (const auto& v : root->children) {
        if (v.name != "vehicle") {
            continue;
        }
        const auto prototype = v.get_string("prototype");
        if (!prototype || prototype->empty()) {
            continue;
        }
        out.push_back({*prototype, std::max<std::int32_t>(0, v.get_int("count").value_or(0))});
    }
    return out;
}

} // namespace oe::codec::legacy

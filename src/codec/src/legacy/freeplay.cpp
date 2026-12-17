#include "oe/codec/legacy/freeplay.hpp"

#include "oe/codec/legacy/xml.hpp"
#include "oe/core/text.hpp"

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <string>
#include <string_view>

namespace oe::model {

float FreeplayEventDef::param_float(const std::string& key, float fallback) const {
    const auto it = params.find(key);
    if (it == params.end() || it->second.empty()) {
        return fallback;
    }
    char* end = nullptr;
    const float v = std::strtof(it->second.c_str(), &end);
    return (end != it->second.c_str()) ? v : fallback;
}

std::int32_t FreeplayEventDef::param_int(const std::string& key, std::int32_t fallback) const {
    const auto it = params.find(key);
    if (it == params.end() || it->second.empty()) {
        return fallback;
    }
    std::int32_t v = fallback;
    const auto [ptr, ec] = std::from_chars(it->second.data(), it->second.data() + it->second.size(), v);
    return (ec == std::errc{} && ptr != it->second.data()) ? v : fallback;
}

} // namespace oe::model

namespace oe::codec::legacy {
namespace {

// Strips XML comments leniently, handling nested "<!--" inside commented-out blocks
// (BFERF/KH fp_params_*.xml contain a nested comment inside <!--<EFPBomber>...-->).
std::string strip_lenient_comments(std::string_view utf8) {
    std::string out;
    out.reserve(utf8.size());
    int depth = 0;
    std::size_t i = 0;
    while (i < utf8.size()) {
        if (utf8.compare(i, 4, "<!--") == 0) {
            ++depth;
            i += 4;
        } else if (depth > 0 && utf8.compare(i, 3, "-->") == 0) {
            --depth;
            i += 3;
        } else {
            if (depth == 0) {
                out.push_back(utf8[i]);
            }
            ++i;
        }
    }
    return out;
}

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
        if (auto v = state.get_float("maxduration")) w.max_seconds = std::max(w.min_seconds, *v);
        if (const auto* fog = state.child("fog")) {
            if (auto v = fog->get_float("intensity")) w.fog = *v;
            if (const auto color = fog->get_string("color")) parse_color(*color, w);
        }
        if (const auto* rain = state.child("rain")) {
            if (auto v = rain->get_float("intensity")) w.rain = *v;
        }
        if (const auto* storm = state.child("storm")) {
            if (auto v = storm->get_float("intensity")) w.storm = *v;
            if (auto v = storm->get_float("speed")) w.storm_speed = *v;
        }
        if (const auto* flash = state.child("flash")) {
            if (auto v = flash->get_float("frequencyfactor")) w.flash = *v;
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
    const std::string utf8 = strip_lenient_comments(text::decode_legacy_text(data));
    auto doc = read_legacy_xml(ByteView{reinterpret_cast<const std::uint8_t*>(utf8.data()), utf8.size()});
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

} // namespace oe::codec::legacy

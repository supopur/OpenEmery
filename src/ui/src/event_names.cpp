#include "oe/ui/event_names.hpp"

#include <utility>

namespace oe::ui {
namespace {

bool blank(std::string_view s) {
    return s.find_first_not_of(" \t\r\n") == std::string_view::npos;
}

struct Named {
    std::string_view what, id;
};

// Events that happen in several ways: the dispatcher's line tells which. Only for these, since mods
// give other events any line they like (BFERF's hostage taking has the amok run's).
constexpr Named kVariants[] = {
    {"ID_SUPERV_EVENT03", "SHORTCIRCUIT_HOUSE"},
    {"ID_SUPERV_EVENT04", "SHORTCIRCUIT_PERSON"},
    {"ID_SUPERV_EVENT05", "SHORTCIRCUIT_HOUSEANDPERSON"},
    {"ID_SUPERV_EVENT28", "CIGARETTE"},
    {"ID_SUPERV_EVENT29", "FLAMMABLE_LIQUID"},
    {"ID_SUPERV_EVENT30", "FIREWORKS"},
    {"ID_SUPERV_EVENT31", "ELECTRIC_DEFECT"},
    {"ID_SUPERV_EVENT32", "EXPLOSION"},
    {"ID_SUPERV_EVENT33", "RANDOMFIRE_UNKNOWN"},
    {"ID_SUPERV_EVENT34", "AUTO_IGNITION"},
    {"ID_SUPERV_EVENT35", "OPEN_FIRE"},
    {"ID_SUPERV_EVENT41", "BOMB_EXPLOSION"},
    {"ID_SUPERV_EVENT42", "SEWERAGE_EXPLOSION"},
};
constexpr std::string_view kVaried[] = {"ShortCircuit", "Cigarette", "GasExplosion", "RandomFire"};

// Events whose text id is not simply their name in upper case.
constexpr Named kSpelt[] = {
    {"AmokDrive", "ID_FREEPLAYDELUXE_EVENT_AMOKDRIVER"},
    {"BecomingMurderer", "ID_FREEPLAY_EVENT_MURDER"},
    {"BirdFlu", "ID_FREEPLAYDELUXE_EVENT_BIRDS"},
    {"CirculatoryCollapse", "ID_FREEPLAY_EVENT_CIRCULATORY_COLLAPSE"},
    {"ElectricShock", "ID_FREEPLAYDELUXE_EVENT_ELECTRICITY"},
    {"FoodPoisoning", "ID_FREEPLAY_EVENT_FOOD_POISONING"},
    {"GasExplosion", "ID_FREEPLAY_EVENT_EXPLOSION"},
    {"RailwayCrossingFailure", "ID_FREEPLAY_EVENT_DEFECTIVERAILWAYGATE"},
    {"RandomFire", "ID_FREEPLAY_EVENT_RANDOMFIRE_UNKNOWN"},
    {"RiotMob", "ID_FREEPLAY_EVENT_RIOT_MOB"},
    {"ShortCircuit", "ID_FREEPLAY_EVENT_SHORTCIRCUIT_HOUSE"},
    {"SuicideDrowning", "ID_FREEPLAY_EVENT_SUICIDE"},
    {"SuicideTrack", "ID_FREEPLAY_EVENT_SUICIDE_TRACK"},
    {"SuicideWindow", "ID_FREEPLAY_EVENT_SUICIDE_WINDOW"},
    {"TrafficLightFailure", "ID_FREEPLAY_EVENT_DEFECTIVETRAFFICLIGHT"},
    {"Zombie", "ID_FREEPLAYDELUXE_EVENT_HALLOWEEN"},
};

std::string id_of(std::string_view name) {
    for (const Named& s : kSpelt) {
        if (s.what == name) return std::string(s.id);
    }
    std::string id = "ID_FREEPLAY_EVENT_";
    for (const char c : name) {
        id += c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
    }
    return id;
}

bool varied(std::string_view name) {
    for (const std::string_view v : kVaried) {
        if (v == name) return true;
    }
    return false;
}

// "CivilcarDefect" as "Civilcar Defect".
std::string spaced(std::string_view name) {
    std::string out;
    for (const char c : name) {
        if (c >= 'A' && c <= 'Z' && !out.empty()) out += ' ';
        out += c;
    }
    return out;
}

} // namespace

std::string event_title(const model::StringTable& strings, std::string_view type, const std::string& key) {
    std::string_view name = type;
    for (const std::string_view prefix : {std::string_view("EFPEvent"), std::string_view("EFP")}) {
        if (name.starts_with(prefix)) {
            name.remove_prefix(prefix.size());
            break;
        }
    }
    const auto known = [&](const std::string& id) {
        const std::string* t = strings.find(id);
        return t && !blank(*t);
    };
    if (!name.empty()) {
        if (varied(name)) {
            for (const Named& v : kVariants) {
                if (v.what != key) continue;
                if (std::string id = "ID_FREEPLAY_EVENT_" + std::string(v.id); known(id)) return id;
            }
        }
        if (std::string id = id_of(name); known(id)) return id;
    }
    // "Vehicle on fire! +++ Vehicle fire, caused by ...": the part before the plus signs.
    std::string text = strings.text(key);
    if (const auto cut = text.find("+++"); cut != std::string::npos) {
        text.resize(cut);
        while (!text.empty() && text.back() == ' ') text.pop_back();
    }
    // BFERF blanks the dispatcher's lines; other mods leave ids without an entry.
    const bool raw = text == key && key.starts_with("ID_");
    if ((blank(text) || raw) && !name.empty()) return spaced(name);
    return text;
}

std::string ticker_text(const model::StringTable& strings, const std::string& text,
                        const std::function<std::string()>& title) {
    if (!text.starts_with("ID_SUPERV_")) return text;
    const std::string* line = strings.find(text);
    return line && !blank(*line) ? text : title();
}

} // namespace oe::ui

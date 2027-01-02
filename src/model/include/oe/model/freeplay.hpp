#pragma once
// Freeplay parameters (Specs/fp_params_*.xml): scalars, rating weights, cleanup,
// weather, and EFP* event definitions. Format-free (UTF-8).

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace oe::model {

struct FreeplayRatingWeights {
    float burning_houses = 15.0f;
    float burning_objects = 8.0f;
    float gangsters = 10.0f;
    float injured_persons = 8.0f;
    float dead_persons = 5.0f;
    float contaminated_persons = 10.0f;
};

struct FreeplayRating {
    float upper_limit_easy = 35.0f;
    float upper_limit_medium = 50.0f;
    float upper_limit_hard = 75.0f;
    float challenge_abort_rating_difference = 100.0f;
    float time_factor = 0.0f;
    FreeplayRatingWeights weights;
};

struct FreeplayCleanup {
    float wait_min = 300.0f;
    float wait_max = 600.0f;
    float chopped_tree_no_people = 8.0f;
    float chopped_tree_no_fire = 50.0f;
    float killed_person_radius = 20.0f;
    float delete_object_radius = 20.0f;
    float delete_wreck_radius = 20.0f;
};

struct FreeplayEventDef {
    std::string name; // e.g. "EFPRandomFire", "EFPEventHeartAttack"
    bool enabled = false;
    float average_frequency = 0.0f; // per 10 minutes
    std::int32_t worth = 0;
    std::string supervisor_start;
    std::string supervisor_finish;
    float min_duration_offset = 0.0f;
    std::unordered_map<std::string, std::string> params;

    float param_float(const std::string& key, float fallback) const;
    std::int32_t param_int(const std::string& key, std::int32_t fallback) const;
};

// A part of the day with its own event and traffic frequencies (<timezones>).
struct FreeplayTimezone {
    float start_seconds = 0; // after midnight; it lasts until the next one starts
    // By the XML's tag in lower case ("pickpocketing", "vehicletraffic", ...).
    std::unordered_map<std::string, float> factors;
};

struct FreeplayWeatherNext {
    std::string state;
    float weight = 1;
};

// One state of the weather's chain (<climate><weather>).
struct FreeplayWeather {
    std::string name;
    float change_seconds = 15; // how long the change into it takes
    float min_seconds = 60;
    float max_seconds = 180;
    float fog = 0;
    float fog_red = 1, fog_green = 1, fog_blue = 1;
    float rain = 0;
    float storm = 0;
    float storm_speed = 0;
    float flash = 0; // lightning frequency factor
    std::vector<FreeplayWeatherNext> next;
    std::optional<float> snow; // Unset leaves map or script snow alone; zero clears it.
    std::string sound;
    std::string sound2;
};

// One line of Specs/freeplaybase*.xml: how many of a vehicle the players own when free play
// starts (docs/sim.md "Purchase").
struct FreeplayBaseVehicle {
    std::string prototype; // as the file writes it
    std::int32_t count = 0;
    bool operator==(const FreeplayBaseVehicle&) const = default;
};

struct FreeplayParams {
    float min_duration_between_events = 30.0f;
    float max_idle_duration = 5.0f;
    std::uint32_t seed = 0;
    float buy_factor = 10.0f;
    float sell_factor = 0.5f;
    float global_event_frequency_factor = 1.0f;
    float time_speed_factor = 1.0f;
    std::int32_t start_budget = 75000;
    std::int32_t max_budget = 160000;
    std::int32_t earnings = 30000;
    float squad_price_growth = 30.0f;
    std::int32_t max_parking_space = 35;
    float initial_event_frequency_boost = 100000.0f;
    float initial_event_wait_duration = 5.0f;
    float start_time_seconds = 7.5f * 3600.0f; // "7:30"
    float initial_score_per_minute = 500.0f;
    float contamination_range = 10.0f;
    float train_cycle = 240.0f;
    std::string initial_weather = "fair";
    // Money for each injured person taken off the map alive (InjuredSavedReward; only the
    // master Specs/freeplayparameters.xml has it). Unset: the file does not say.
    std::optional<std::int32_t> injured_saved_reward;
    // Score<Name> values (master file only): money for a finished event, by the event's name
    // without its "EFPEvent" / "EFP" prefix ("HeartAttack" for EFPEventHeartAttack).
    std::map<std::string, std::int32_t, std::less<>> event_scores;

    FreeplayRating rating;
    FreeplayCleanup cleanup;
    std::vector<FreeplayEventDef> events;
    std::vector<FreeplayTimezone> timezones; // by start time
    std::vector<FreeplayWeather> climate;
};

} // namespace oe::model

#pragma once

#include "oe/sim/ids.hpp"
#include "oe/sim/interface_state.hpp"

#include <cmath>
#include <unordered_map>

namespace oe::sim {

// Script-side controls, separate from the weather the world is interpolating towards.
struct WeatherControls {
    unsigned char fog_color[3] = {255, 255, 255};
    bool hail = false;
    float rain = 0, snow = 0, fog = 0, storm = 0, flash = 0, storm_speed = 0;
    bool rain_on = false, snow_on = false, fog_on = false, storm_on = false, flash_on = false;
};

// Only navigator is sent to this player's client. The rest answers script queries.
struct PlayerInterface {
    NavigatorState navigator;
    std::string ordered, targeted_order;
    float mouse_x = 0, mouse_y = 0;
    MouseButtons mouse_buttons;
    std::uint32_t next_screen_request = 0;
    std::string tutorial_message;
    std::uint32_t briefing_notice = 0; // request whose text follows SetMission until dismissed
    double tutorial_end = 0;

    NavigatorState view(double now) const {
        auto result = navigator;
        if (result.instruction.empty() && now < tutorial_end) result.instruction = tutorial_message;
        return result;
    }

    void report_mouse(float x, float y) {
        if (std::isfinite(x) && std::isfinite(y)) {
            mouse_x = x;
            mouse_y = y;
        }
    }

    void report_order(const std::string& unit, bool targeted) {
        ordered = unit;
        if (targeted) targeted_order = unit;
    }
};

// Owned by the simulation and accessed on its thread only.
class ScriptPresentation {
  public:
    WeatherControls weather;
    PlayerInterface& player(PlayerId id) { return players_[id.value]; }

  private:
    std::unordered_map<std::uint32_t, PlayerInterface> players_;
};

} // namespace oe::sim

#include "oe/sim/simulation.hpp"

namespace oe::sim {

void Simulation::apply(const CommandMessage& msg) {
    struct Mute { // what a command changes at once asks no hook (D-184)
        int& count;
        explicit Mute(int& n) : count(n) { ++count; }
        ~Mute() { --count; }
    } mute{hook_mute_};
    if (const auto* hose = msg.command.get_if<cmd::HoseOrder>()) {
        if (msg.issuer == kSystemPlayer && !hose_order(*hose)) rejection_ = "no such hose or point, or a bad value";
        return;
    }
    // A handler consumes its command even when it rejects the request.
    if (apply_hooks(msg) || apply_runtime_map(msg) || apply_equipment(msg) || apply_violence(msg) ||
        apply_arrest(msg) || apply_ladder(msg) || apply_water_air(msg) || apply_physics(msg) ||
        apply_vehicle(msg) || apply_scene(msg) || apply_custom_action(msg) || apply_sounds(msg) ||
        apply_data(msg) || apply_tags(msg) || apply_timers(msg) || apply_events(msg) ||
        apply_script_ui(msg) || apply_freeplay(msg) || apply_callouts(msg) || apply_weather(msg) ||
        apply_look(msg) || apply_effects(msg) || apply_presentation(msg) || apply_mission(msg) ||
        apply_fleet(msg)) {
        return;
    }
    if (apply_person_orders(msg) || apply_movement_orders(msg) || apply_world_settings(msg) ||
        apply_object_controls(msg) || apply_unit_changes(msg) || apply_fire_orders(msg)) {
        return;
    }
    apply_visual_orders(msg);
}

} // namespace oe::sim

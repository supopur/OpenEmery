# The game simulation: world state, commands, navigation, fixed-tick update.
# Runs headless; no GPU or SDL.
find_package(Threads REQUIRED)
add_library(oe_sim
  src/commands.cpp
  src/world.cpp
  src/nav_grid.cpp
  src/nav_mesh.cpp
  src/walk_batch.cpp
  src/road_graph.cpp
  src/road_rules.cpp
  src/simulation.cpp
  src/contamination.cpp
  src/traffic_lights.cpp
  src/traffic_control.cpp
  src/parking.cpp
  src/path_trace.cpp
  src/obstacles.cpp
  src/vehicle_detour.cpp
  src/vehicle_local.cpp
  src/behaviour.cpp
  src/equipment.cpp
  src/water.cpp
  src/aerial.cpp
  src/water_worker.cpp
  src/orders.cpp
  src/pursuit.cpp
  src/ladder.cpp
  src/violence.cpp
  src/struggle.cpp
  src/sustained.cpp
  src/gangsters.cpp
  src/crowds.cpp
  src/water_air.cpp
  src/fire.cpp
  src/fire_params.cpp
  src/fire_frame.cpp
  src/persons.cpp
  src/physics.cpp
  src/presentation.cpp
  src/simulation_physics.cpp
  src/vehicle_body.cpp
  src/vehicle_damage.cpp
  src/clear_run.cpp
  src/scene.cpp
  src/sounds.cpp
  src/virtual_areas.cpp
  src/data.cpp
  src/spatial_index.cpp
  src/tags.cpp
  src/timers.cpp
  src/events.cpp
  src/freeplay.cpp
  src/freeplay_hostages.cpp
  src/freeplay_driving.cpp
  src/freeplay_theft.cpp
  src/freeplay_track.cpp
  src/freeplay_incidents.cpp
  src/freeplay_rescues.cpp
  src/freeplay_trains.cpp
  src/fleet.cpp
  src/mission.cpp
  src/script_ui.cpp
  src/callouts.cpp src/mod_config.cpp src/weather.cpp src/simulation_weather.cpp
  src/simulation_look.cpp
  src/queries.cpp
  src/lod.cpp
  src/simulation_lod.cpp
)
add_library(oe::sim ALIAS oe_sim)
target_include_directories(oe_sim PUBLIC include)
target_link_libraries(oe_sim PUBLIC oe::core oe::model Threads::Threads PRIVATE Jolt oe_recast)
oe_set_warnings(oe_sim)

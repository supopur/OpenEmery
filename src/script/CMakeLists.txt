# Legacy script host: CINT (third_party/cint) with the generated bindings of the
# Emergency 4 script API. Only this library sees CINT; its public headers do not.
add_library(oe_script
  src/legacy_host.cpp
  src/legacy_command_dispatch.cpp
  src/legacy_preprocess.cpp
  src/cint_support.cpp
  src/api/bridge.cpp
  src/api/oe_core.cpp
  src/api/oe_unit.cpp
  src/api/command_box.cpp
  src/api/object_animation.cpp
  src/api/commands.cpp
  src/api/create_objects.cpp
  src/api/data.cpp
  src/api/equipment.cpp
  src/api/execute_command.cpp
  src/api/fire.cpp
  src/api/freeplay.cpp
  src/api/mission.cpp
  src/api/game_queries.cpp
  src/api/interface.cpp
  src/api/ladder_basket.cpp
  src/api/math.cpp
  src/api/objects.cpp
  src/api/object_queries.cpp
  src/api/oe_fire.cpp
  src/api/oe_rules.cpp
  src/api/script_objects.cpp
  src/api/strings.cpp
  src/api/system.cpp
  src/api/tags.cpp
  src/api/timer.cpp
  src/api/event.cpp
  src/api/oe_hook.cpp
  src/api/oe_players.cpp
  src/api/ui.cpp
  src/api/game_dialog.cpp
  src/script_report.cpp
  src/api/callout.cpp src/api/config.cpp
  src/api/units.cpp
  src/api/unit_kinds.cpp
  src/api/water_air.cpp
  src/api/vehicle_load.cpp
  src/api/vehicle_lights.cpp
  src/api/oe_lights.cpp
  src/api/oe_weather.cpp
  src/api/oe_action.cpp
  src/api/oe_scene.cpp
  src/api/oe_physics.cpp
  src/api/oe_vehicle.cpp
  src/api/oe_traffic.cpp
  src/api/oe_economy.cpp
  src/api/oe_profile.cpp
  src/api/oe_damage.cpp
  src/api/oe_effect.cpp
  src/api/oe_hose.cpp
  src/api/oe_trapped.cpp
  src/api/oe_look.cpp
  src/api/oe_map.cpp
  src/api/persons.cpp
  src/api/arrest.cpp
  src/api/person_state.cpp
  src/api/selection.cpp
  src/api/paths_math.cpp
  src/api/range_queries.cpp
  src/api/behaviour.cpp
  src/api/audio.cpp
  src/api/camera.cpp
  src/api/messages.cpp
  src/api/placement.cpp
  src/api/violence.cpp

  src/api/open_houses.cpp
  src/api/police.cpp
  src/api/police_npc.cpp
  src/api/query.cpp
  src/api/markers.cpp
  src/api/water.cpp
  src/api/aerial.cpp
  src/api/towing.cpp
  src/api/physics.cpp
  generated/legacy_api_dict.cpp
  generated/legacy_api_stubs.cpp
  generated/legacy_api_table.cpp
)
add_library(oe::script ALIAS oe_script)
target_include_directories(oe_script
  PUBLIC include
  PRIVATE src generated)
target_link_libraries(oe_script PUBLIC oe::core oe::sim PRIVATE oe::vfs oe::codec oe::cint)
oe_set_warnings(oe_script)

# The generated dictionary follows CINT's conventions (C casts, unused parameters,
# a function per API entry): our warnings would only be noise there.
if(MSVC)
  set_source_files_properties(generated/legacy_api_dict.cpp PROPERTIES COMPILE_OPTIONS "/W1;/bigobj")
else()
  set_source_files_properties(generated/legacy_api_dict.cpp PROPERTIES
    COMPILE_OPTIONS "-Wno-old-style-cast;-Wno-unused-parameter;-Wno-shadow;-Wno-conversion")
endif()

# One test executable per module (test folder), so a change rebuilds and relinks only the
# tests of the module it touched:
#
#   cmake --build --preset check --target oe_tests_sim
#   ctest --preset check -L sim
#
# `oe_tests` builds them all. Test names must be unique across all of them (checked by the
# test "test names are unique across modules").

# The shared doctest main. Real standard headers instead of doctest's own forward
# declarations, which new MSVC versions reject (C5285).
add_library(oe_test_main STATIC main.cpp)
target_link_libraries(oe_test_main PUBLIC doctest::doctest)
target_compile_definitions(oe_test_main PUBLIC DOCTEST_CONFIG_USE_STD_HEADERS)
oe_set_warnings(oe_test_main)

# One CTest test per doctest test case, so `ctest -j` uses every core.
include(${PROJECT_SOURCE_DIR}/cmake/DiscoverDoctest.cmake)

add_custom_target(oe_tests)

# oe_add_tests(<module> LIBS <library>... SOURCES <file>...): the executable
# oe_tests_<module>, its tests labelled <module>.
function(oe_add_tests module)
  cmake_parse_arguments(ARG "" "" "LIBS;SOURCES" ${ARGN})
  set(target oe_tests_${module})
  add_executable(${target} ${ARG_SOURCES})
  if(MSVC)
    target_sources(${target} PRIVATE "${PROJECT_SOURCE_DIR}/cmake/Utf8.manifest") # like the programs
  endif()
  target_link_libraries(${target} PRIVATE oe_test_main ${ARG_LIBS})
  oe_set_warnings(${target})
  # MSVC: int to float inside std::pair in the tests' data, which Clang lets pass.
  target_compile_options(${target} PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/wd4244>)
  if(MSVC)
    # Scripts run on the main thread here, which gets 1 MB on Windows; as much as the server thread has.
    target_link_options(${target} PRIVATE /STACK:16777216)
  endif()
  oe_discover_doctest(${target} LABEL ${module})
  add_dependencies(oe_tests ${target})
endfunction()

if(TARGET oe_assets)
  oe_add_tests(assets
    LIBS oe::assets oe::codec oe::vfs
    SOURCES
      assets/test_person_scale.cpp
      assets/test_baked_mesh.cpp
      assets/test_material_maps.cpp
      assets/test_openings.cpp
      assets/test_texture_pixels.cpp
  )
endif()

oe_add_tests(materials
  LIBS oe::materials oe::codec
  SOURCES
    materials/test_convert.cpp
    materials/test_import.cpp
    materials/test_material_file.cpp
)

oe_add_tests(core
  LIBS oe::core oe::model
  SOURCES
    core/test_bytes.cpp
    core/test_text.cpp
    core/test_math.cpp
    core/test_spsc_queue.cpp
    core/test_parallel.cpp
)

oe_add_tests(crash
  LIBS oe::crash
  SOURCES
    crash/test_report.cpp
    crash/test_script_errors.cpp
    crash/test_send.cpp
)
target_include_directories(oe_tests_crash PRIVATE "${PROJECT_SOURCE_DIR}/src/crash/src")

oe_add_tests(vfs
  LIBS oe::vfs ZLIB::ZLIB
  SOURCES
    vfs/test_path.cpp
    vfs/test_container.cpp
    vfs/test_vfs.cpp
    vfs/test_pack.cpp
    vfs/test_game_data.cpp
)

oe_add_tests(model
  LIBS oe::model
  SOURCES
    model/test_property_tree.cpp
    model/test_map_children.cpp
    model/test_dents.cpp model/test_key_settings.cpp
)

oe_add_tests(codec
  LIBS oe::codec oe::vfs oe::model ZLIB::ZLIB
  SOURCES
    codec/test_controls.cpp
    codec/test_e4m.cpp
    codec/test_e4m_game_data.cpp
    codec/test_e4mod.cpp
    codec/test_e4p.cpp
    codec/test_e4p_game_data.cpp
    codec/test_lights.cpp
    codec/test_lights_game_data.cpp
    codec/test_light_setup.cpp
    codec/test_native_map.cpp
    codec/test_native_roads.cpp
    codec/test_scene.cpp
    codec/test_rules_file.cpp
    codec/test_floor_import.cpp
    codec/test_native_prototype.cpp
    codec/test_gltf.cpp
    codec/test_gltf_materials.cpp
    codec/test_native_prototype_game_data.cpp
    codec/test_fire_game_data.cpp
    codec/test_v3o.cpp
    codec/test_v3o_game_data.cpp
    codec/test_vmo.cpp
    codec/test_vmo_game_data.cpp
    codec/test_smu.cpp
    codec/test_tex_vsf.cpp
    codec/test_tex_vsf_game_data.cpp
    codec/test_smu_game_data.cpp
    codec/test_fonts.cpp
    codec/test_fonts_game_data.cpp
    codec/test_audio.cpp
    codec/test_audio_game_data.cpp
    codec/test_freeplay_params.cpp
    codec/test_campaign.cpp
    codec/test_markers.cpp
    codec/test_soundtracks.cpp
    codec/test_terrain_types.cpp
    codec/test_animation_info.cpp
    codec/test_ui.cpp
    codec/test_toml.cpp
    codec/test_mod_config.cpp
    codec/test_mod_info.cpp
    codec/test_compat.cpp
    codec/test_look.cpp
    codec/test_mpeg.cpp
    codec/test_mpeg_game_data.cpp
)

oe_add_tests(image
  LIBS oe::codec oe::vfs oe::stb ZLIB::ZLIB
  SOURCES
    image/test_png.cpp
    image/test_dds.cpp
    image/test_bc1.cpp
    image/test_block.cpp
    image/test_exr.cpp
    image/test_truetype.cpp
    image/test_dds_game_data.cpp
)

oe_add_tests(render
  LIBS oe::render oe::codec oe::vfs
  SOURCES
    render/test_soft_ui.cpp
    render/test_render_math.cpp
    render/test_camera.cpp
    render/test_shot.cpp
    render/test_model_streaming.cpp
    render/test_texture_streaming.cpp
    render/test_model_prepare.cpp
    render/test_script_camera.cpp
    render/test_animation.cpp
    render/test_person_pose.cpp
    render/test_floor_tiles.cpp
    render/test_terrain.cpp
    render/test_large_maps.cpp
    render/test_instances.cpp
    render/test_mesh_order.cpp
    render/test_mesh_simplify.cpp
    render/test_shadows.cpp
    render/test_water.cpp
    render/test_overlays.cpp
    render/test_lamps.cpp
    render/test_hose.cpp
    render/test_hero_lights.cpp
    render/test_fire.cpp
    render/test_combat.cpp
    render/test_dents.cpp
    render/test_removed_part.cpp
    render/test_roof_cut.cpp
    render/test_crash_debris.cpp
    render/test_loose_wheel.cpp
    render/test_lights.cpp
    render/test_light_setup_render.cpp
    render/test_daylight.cpp
    render/test_look.cpp
    render/test_graphics_settings.cpp
    render/test_smaa.cpp
    render/test_ssr.cpp
    render/test_ray_ao.cpp
    render/test_ray_tracing.cpp
    render/test_night_windows.cpp
    render/test_slush_map.cpp
    render/test_weather_textures.cpp render/test_sky.cpp
    render/test_precipitation.cpp
    render/test_snowflakes.cpp
    render/test_storm.cpp
    render/test_target_highlight.cpp
    render/test_map_placement_game_data.cpp
)

oe_add_tests(audio
  LIBS oe::audio oe::codec oe::vfs
  SOURCES
    audio/test_spatial.cpp
    audio/test_engine.cpp
    audio/test_fire_sound.cpp
    audio/test_script_sounds.cpp
    audio/test_music.cpp
    audio/test_thunder.cpp
    audio/test_combat_sounds.cpp
)

oe_add_tests(script
  LIBS oe::script oe::sim oe::codec oe::vfs
  SOURCES
    script/test_fire_bridge.cpp
    script/test_freeplay_bridge.cpp
    script/test_mission_bridge.cpp
    script/test_game_queries_bridge.cpp
    script/test_legacy_commands.cpp
    script/test_command_dispatch.cpp
    script/test_create_objects_bridge.cpp
    script/test_data_bridge.cpp
    script/test_message_texts_bridge.cpp
    script/test_query_bridge.cpp
    script/test_look_bridge.cpp
    script/test_query_calls_bridge.cpp
    script/test_tags_bridge.cpp
    script/test_timers_bridge.cpp
    script/test_weather_bridge.cpp
    script/test_scene_bridge.cpp
    script/test_action_bridge.cpp
    script/test_physics_api_bridge.cpp
    script/test_vehicle_bridge.cpp
    script/test_effect_bridge.cpp
    script/test_hose_bridge.cpp
    script/test_rules_bridge.cpp
    script/test_api_cleanup_bridge.cpp
    script/test_traffic_bridge.cpp
    script/test_map_bridge.cpp
    script/test_economy_bridge.cpp
    script/test_events_bridge.cpp
    script/test_hook_bridge.cpp
    script/test_players_bridge.cpp
    script/test_ui_bridge.cpp
    script/test_input_bridge.cpp
    script/test_unit_bridge.cpp
    script/test_arrest_bridge.cpp
    script/test_arrest_scripts_game_data.cpp
    script/test_unit_kinds_bridge.cpp
    script/test_vehicle_load_bridge.cpp
    script/test_vehicle_lights_bridge.cpp
    script/test_ladder_basket_bridge.cpp
    script/test_equipment_bridge.cpp
    script/test_execute_command_bridge.cpp
    script/test_objects_in_range_bridge.cpp
    script/test_user_data_bridge.cpp
    script/test_vehicle_list_bridge.cpp
    script/test_bounding_radius_bridge.cpp
    script/test_object_queries_bridge.cpp
    script/test_casualty_bridge.cpp
    script/test_person_state_bridge.cpp
    script/test_behaviour_bridge.cpp
    script/test_selection_bridge.cpp
    script/test_paths_math_bridge.cpp
    script/test_range_queries_bridge.cpp
    script/test_parking_bridge.cpp
    script/test_open_houses_bridge.cpp
    script/test_police_bridge.cpp
    script/test_towing_bridge.cpp
    script/test_violence_bridge.cpp
    script/test_police_npc_bridge.cpp
    script/test_object_animation_bridge.cpp
    script/test_water_air_bridge.cpp
    script/test_physics_bridge.cpp
    script/test_audio_bridge.cpp
    script/test_legacy_host.cpp
    script/test_native_compiler.cpp
    script/test_native_parity.cpp
    script/test_cint_caches.cpp
    script/test_legacy_scripts_game_data.cpp
    script/test_unit_scripts_game_data.cpp
    script/test_bferf_fire_service_game_data.cpp
    script/test_rosenburg_game_data.cpp
    script/test_bferf_kripo_game_data.cpp
    script/test_equipment_scripts_game_data.cpp
    script/test_siren_scripts_game_data.cpp
    script/test_freeplay_start_game_data.cpp
    script/test_winterberg_game_data.cpp
    script/test_police_game_data.cpp
    script/test_callout_bridge.cpp script/test_config_bridge.cpp script/test_core_game_data.cpp
)
# The generated legacy API declarations (enum values as the scripts see them).
target_include_directories(oe_tests_script PRIVATE ${PROJECT_SOURCE_DIR}/src/script/generated)
# Test scripts in the original dialect.
target_compile_definitions(oe_tests_script PRIVATE OE_TEST_SCRIPT_DIR="${CMAKE_CURRENT_SOURCE_DIR}/script/scripts"
                                                   OE_TEST_MODS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/mods")

oe_add_tests(roads
  LIBS oe::roads
  SOURCES
    roads/test_road_edit.cpp
    roads/test_road_lanes.cpp
    roads/test_road_layout.cpp
    roads/test_road_surfaces.cpp
)

oe_add_tests(sim
  LIBS oe::sim oe::roads oe::codec oe::vfs
  SOURCES
    sim/test_commands.cpp
    sim/test_command_dispatch.cpp
    sim/test_rules.cpp
    sim/test_road_rules.cpp
    sim/test_script_ui.cpp
    sim/test_ui_documents.cpp
    sim/test_callouts.cpp sim/test_mod_config.cpp
    sim/test_data.cpp
    sim/test_queries.cpp
    sim/test_tags.cpp
    sim/test_timers.cpp
    sim/test_weather.cpp sim/test_look_override.cpp
    sim/test_events.cpp
    sim/test_hooks.cpp
    sim/test_damage_events.cpp
    sim/test_freeplay.cpp
    sim/test_freeplay_incidents.cpp
    sim/test_freeplay_trains.cpp
    sim/test_fleet.cpp
    sim/test_economy.cpp
    sim/test_mission.cpp
    sim/test_fire.cpp
    sim/test_fire_game_data.cpp
    sim/test_fire_frame.cpp
    sim/test_navigation.cpp
    sim/test_runtime_map.cpp
    sim/test_nav_mesh.cpp
    sim/test_under_bridges.cpp
    sim/test_simulation.cpp
    sim/test_vehicle_routes.cpp
    sim/test_traffic.cpp
    sim/test_unit_actions.cpp
    sim/test_parking.cpp
    sim/test_police_orders.cpp
    sim/test_pursuit.cpp
    sim/test_local_driving.cpp
    sim/test_vehicle_handling.cpp
    sim/test_hitch.cpp
    sim/test_towing.cpp
    sim/test_lod.cpp
    sim/test_equipment.cpp
    sim/test_hose.cpp
    sim/test_water_supply.cpp
    sim/test_persons.cpp
    sim/test_behaviour.cpp
    sim/test_violence.cpp
    sim/test_arrest.cpp
    sim/test_keep_action.cpp
    sim/test_gangsters.cpp
    sim/test_ladder.cpp
    sim/test_water_air.cpp
    sim/test_lights.cpp
    sim/test_physics.cpp
    sim/test_road_closures.cpp
    sim/test_vehicle_body.cpp
    sim/test_vehicle_damage.cpp
    sim/test_effects.cpp
    sim/test_clear_run.cpp
    sim/test_scene.cpp
    sim/test_custom_action.cpp
    sim/test_sounds.cpp
    sim/test_sim_game_data.cpp
)
# The rules test checks docs/modding/rules.md against the table.
target_compile_definitions(oe_tests_sim PRIVATE OE_DOCS_DIR="${PROJECT_SOURCE_DIR}/docs")

oe_add_tests(ui
  LIBS oe::ui oe::codec oe::vfs
  SOURCES
    ui/test_panel.cpp
    ui/test_script_ui.cpp
    ui/test_options_menu.cpp
    ui/test_hud_callouts.cpp
    ui/test_hud_layout.cpp
    ui/test_hud_vehicle_info.cpp
    ui/test_hud_purchase.cpp
    ui/test_ticker.cpp
    ui/test_event_names.cpp
    ui/test_hud_game_data.cpp
    ui/test_supervisor.cpp
    ui/test_modern_kit.cpp
)

oe_add_tests(webui LIBS oe::webui oe::ui SOURCES webui/test_page_host.cpp webui/test_hud_page.cpp
  webui/test_hud_messages_page.cpp webui/test_hud_buy_page.cpp)
target_compile_definitions(oe_tests_webui PRIVATE OE_ENGINE_DATA_DIR="${PROJECT_SOURCE_DIR}/data/engine"
  OE_EXAMPLES_DIR="${PROJECT_SOURCE_DIR}/examples")

if(TARGET oe_drivers)
  oe_add_tests(drivers LIBS oe::drivers oe::codec oe::vfs SOURCES drivers/test_controls.cpp drivers/test_ray_device.cpp
               drivers/test_mod_shaders.cpp drivers/test_msaa.cpp drivers/test_video_writer.cpp)
  target_compile_definitions(oe_tests_drivers PRIVATE OE_SHADER_DIR="${PROJECT_SOURCE_DIR}/src/drivers/shaders")
endif()

if(TARGET oe-game-online)
  target_sources(oe_tests_drivers PRIVATE drivers/test_online_process.cpp)
  # Use the same adjacent helper that ships with the game.
  set_target_properties(oe_tests_drivers PROPERTIES RUNTIME_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:oe-game>")
  add_dependencies(oe_tests_drivers oe-game-online)
endif()

oe_add_tests(studio
  LIBS oe::studio
  SOURCES
    studio/test_studio_curves.cpp
    studio/test_studio_film.cpp
)

oe_add_tests(net
  LIBS oe::net oe::vfs
  SOURCES
    net/test_net.cpp
    net/test_replay.cpp
    net/test_lan.cpp
    net/test_click_selection.cpp
)

oe_add_tests(server
  LIBS oe::crash oe::server oe::net oe::codec
  SOURCES
    server/test_server.cpp
    script/test_emergency_dispatch.cpp
    script/test_mission01_game_data.cpp
    script/test_mission02_game_data.cpp
    script/test_mission03_game_data.cpp
    script/test_mission04_game_data.cpp
    script/test_mission05_game_data.cpp
    script/test_mission06_game_data.cpp
    script/test_mission09_game_data.cpp
    script/test_mission10_game_data.cpp
    script/test_mission16_game_data.cpp
    script/test_mission17_game_data.cpp
    script/test_mission18_game_data.cpp
    script/test_mission20_game_data.cpp
    script/test_mission_rescues_game_data.cpp
    script/test_mission_disasters_game_data.cpp
    server/test_lan_game.cpp
    server/test_map_source.cpp
    server/test_profile.cpp
)

oe_add_tests(editor
  LIBS oe::editor oe::codec oe::bake oe::render oe::vfs oe::script
  SOURCES
    editor/test_preferences.cpp
    editor/test_document_core.cpp
    editor/test_project.cpp
    editor/test_bake.cpp
    editor/test_mod_bake.cpp
    bake/test_bake_materials.cpp
    editor/test_vehicle_import.cpp
    editor/test_vehicle_edit.cpp
    editor/test_native_map.cpp
    editor/test_assets.cpp
    editor/test_map.cpp
    editor/test_mutation.cpp
    editor/test_edit.cpp
    editor/test_entity_edit.cpp
    editor/test_landscape.cpp
    editor/test_road_commands.cpp
    editor/test_map_properties.cpp
    editor/test_light_edit.cpp
    editor/test_light_shapes.cpp
    editor/test_view_axes.cpp
    editor/test_viewport.cpp
    editor/test_modal.cpp
    editor/test_new_prototype.cpp
    editor/test_asset_folders.cpp
    editor/test_pick_list.cpp
    editor/test_material_document.cpp
)

# The author tools. The shader one needs glslangValidator and spirv-cross and is skipped without.
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
  add_test(NAME "mod shader compiler workflow"
    COMMAND "${Python3_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_mod_shaders.py")
  set_tests_properties("mod shader compiler workflow" PROPERTIES LABELS tools SKIP_RETURN_CODE 77 TIMEOUT 600)
  add_test(NAME "generated shaders match their sources"
    COMMAND "${Python3_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_shaders_generated.py")
  set_tests_properties("generated shaders match their sources" PROPERTIES LABELS tools)
  if(TARGET oe-tool)
    add_test(NAME "material pack tool"
      COMMAND "${Python3_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_materials.py"
              "$<TARGET_FILE:oe-tool>")
    set_tests_properties("material pack tool" PROPERTIES LABELS tools)
  endif()
endif()

# doctest_discover only sees one executable, so duplicates between modules are checked here.
add_test(NAME "test names are unique across modules"
  COMMAND "${CMAKE_COMMAND}" -D "TEST_DIR=${CMAKE_CURRENT_BINARY_DIR}"
          -P "${PROJECT_SOURCE_DIR}/cmake/CheckTestNames.cmake")

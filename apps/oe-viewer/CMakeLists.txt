find_package(Threads REQUIRED)

# Showing game assets (scene.hpp), shared with oe-editor; loading them is in src/assets.
add_library(oe_view STATIC scene.cpp map_surfaces.cpp road_surfaces.cpp paint_surfaces.cpp view_lights.cpp night_windows.cpp look_view.cpp engine_data.cpp) # map_surfaces: water, decals (D-030, D-031); night_windows: lit house windows
target_include_directories(oe_view PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(oe_view PUBLIC oe::assets oe::roads oe::server Threads::Threads)
oe_set_warnings(oe_view)

add_library(oe_gameplay STATIC main.cpp viewer_options.cpp viewer_benchmark.cpp sim_overlays.cpp sim_animation.cpp sim_picking.cpp
  ray_view.cpp fire_debug.cpp sim_view.cpp contamination_view.cpp lobby.cpp sim_fire.cpp hud_view.cpp
  loading_host.cpp loading_view.cpp # the front end's loading screen
  unit_pictures.cpp # pictures of units from their models
  page_view.cpp # HTML pages of mods
  ui_assets.cpp shot_view.cpp photo_mode.cpp photo_view.cpp # photo mode
  recording.cpp studio_files.cpp cinematic_view.cpp
  studio_view.cpp studio_keys.cpp studio_interface.cpp studio_inspector.cpp studio_timeline.cpp studio_curves.cpp studio_handles.cpp studio_export.cpp
  system_font.cpp input_script.cpp hose_view.cpp supervisor_view.cpp
  scene_parts.cpp roof_view.cpp) # joint scenes: parts off a vehicle, synced crews
target_link_libraries(oe_gameplay PUBLIC oe_view oe::crash oe::sim oe::net oe::studio oe::ui oe::webui oe::soft_window)
oe_set_warnings(oe_gameplay)

# --audio (D-020).
target_sources(oe_gameplay PRIVATE audio.cpp)
target_link_libraries(oe_gameplay PUBLIC oe::audio)

# Thunderstorm: lightning schedule, storm sky and flash, thunder (graphics plan stage 3).
target_sources(oe_gameplay PRIVATE storm_view.cpp)
# The engine's own data folder (D-123): sounds the base game lacks, the interfaces' icons. Packages install it
# as `engine` with the program; developer builds fall back to the source tree. OE_ENGINE_DATA overrides both.
if(NOT OE_WINDOWS_PREVIEW AND NOT OE_MACOS_PREVIEW)
  target_compile_definitions(oe_view PRIVATE OE_ENGINE_DATA_DIR="${PROJECT_SOURCE_DIR}/data/engine")
endif()

# Fire effects driven by hand (--fire, --fire-demo; D-070).
target_sources(oe_gameplay PRIVATE fire_demo.cpp)

# Combat with --sim: blood, hit effects, muzzle flashes, their sounds (docs/presentation.md "Combat").
target_sources(oe_gameplay PRIVATE combat_view.cpp crane_view.cpp debris_view.cpp wheel_view.cpp)

# Developer debug HUD (Dear ImGui, D-086).
file(GLOB OE_DEBUG_PANELS CONFIGURE_DEPENDS "debug_panels/*.cpp")
target_sources(oe_gameplay PRIVATE debug_hud.cpp ${OE_DEBUG_PANELS})
target_include_directories(oe_gameplay PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(oe_gameplay PUBLIC oe_imgui)

add_executable(oe-viewer cli.cpp)
target_link_libraries(oe-viewer PRIVATE oe_gameplay)
oe_set_warnings(oe-viewer)
# Studio by itself: films a recording (docs/studio-plan.md).
add_executable(oe-studio studio_cli.cpp)
target_link_libraries(oe-studio PRIVATE oe_gameplay)
oe_set_warnings(oe-studio)
# Optional internet launcher. Building the viewer alone stays completely independent of Go.
find_program(OE_GO go)
if(OE_GO)
  if(WIN32)
    set(viewer_online_link_options -ldflags=-H=windowsgui)
  endif()
  add_custom_target(oe-online
    COMMAND "${CMAKE_COMMAND}" -E env CGO_ENABLED=0 "${OE_GO}" build -mod=readonly -trimpath
            ${viewer_online_link_options}
            -o "$<TARGET_FILE_DIR:oe-viewer>/oe-online${CMAKE_EXECUTABLE_SUFFIX}" ./cmd/oe-online
    WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}/online"
    DEPENDS oe-viewer
    VERBATIM)
endif()

find_package(Threads REQUIRED)
add_executable(oe-viewer main.cpp assets.cpp fire_debug.cpp scene.cpp sim_view.cpp sim_fire.cpp fire_openings.cpp hud_view.cpp
  system_font.cpp input_script.cpp view_lights.cpp hose_view.cpp order_log.cpp)
target_link_libraries(oe-viewer PRIVATE oe::vfs oe::codec oe::drivers oe::sim oe::script oe::ui Threads::Threads)
oe_set_warnings(oe-viewer)

# --audio (D-020).
target_sources(oe-viewer PRIVATE audio.cpp)
target_link_libraries(oe-viewer PRIVATE oe::audio)

# Water, decals and detail polygons of maps (D-030, D-031).
target_sources(oe-viewer PRIVATE map_surfaces.cpp)

# Fire effects driven by hand (--fire, --fire-demo; D-070).
target_sources(oe-viewer PRIVATE fire_demo.cpp)

# Developer debug HUD (Dear ImGui, D-086).
file(GLOB OE_DEBUG_PANELS CONFIGURE_DEPENDS "debug_panels/*.cpp")
target_sources(oe-viewer PRIVATE debug_hud.cpp ${OE_DEBUG_PANELS})
target_include_directories(oe-viewer PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(oe-viewer PRIVATE oe_imgui)

find_package(Threads REQUIRED)

# Loading and showing game assets (assets.hpp, scene.hpp), shared with oe-editor. It moves to a
# module of its own when the editor's asset database replaces the loader (docs/editor-plan.md 0c).
add_library(oe_view STATIC assets.cpp scene.cpp map_surfaces.cpp) # map_surfaces: water, decals (D-030, D-031)
target_include_directories(oe_view PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(oe_view PUBLIC oe::vfs oe::codec oe::drivers oe::server Threads::Threads)
oe_set_warnings(oe_view)

add_executable(oe-viewer main.cpp fire_debug.cpp sim_view.cpp sim_fire.cpp fire_openings.cpp hud_view.cpp
  system_font.cpp input_script.cpp view_lights.cpp hose_view.cpp)
target_link_libraries(oe-viewer PRIVATE oe_view oe::sim oe::net oe::ui)
oe_set_warnings(oe-viewer)

# --audio (D-020).
target_sources(oe-viewer PRIVATE audio.cpp)
target_link_libraries(oe-viewer PRIVATE oe::audio)

# Fire effects driven by hand (--fire, --fire-demo; D-070).
target_sources(oe-viewer PRIVATE fire_demo.cpp)

# Developer debug HUD (Dear ImGui, D-086).
file(GLOB OE_DEBUG_PANELS CONFIGURE_DEPENDS "debug_panels/*.cpp")
target_sources(oe-viewer PRIVATE debug_hud.cpp ${OE_DEBUG_PANELS})
target_include_directories(oe-viewer PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(oe-viewer PRIVATE oe_imgui)

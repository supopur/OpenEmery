add_executable(oe-tool main.cpp map_tile.cpp mod_bake.cpp scripts.cpp script_bench.cpp missions.cpp assets.cpp material.cpp)
target_link_libraries(oe-tool PRIVATE oe::bake oe::vfs oe::codec oe::script oe::server oe::editor oe::materials)
if(OE_BUILD_VIEWER)
  # Starts the renderer that draws a baked mod's menu pictures.
  target_link_libraries(oe-tool PRIVATE oe::drivers)
  target_compile_definitions(oe-tool PRIVATE OE_TOOL_PICTURES)
endif()
if(MSVC)
  # Scripts run on the main thread here, which gets 1 MB on Windows; as much as the server thread has.
  target_link_options(oe-tool PRIVATE /STACK:16777216)
endif()
oe_set_warnings(oe-tool)

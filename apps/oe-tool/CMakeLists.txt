add_executable(oe-tool main.cpp map_tile.cpp mod_bake.cpp scripts.cpp missions.cpp assets.cpp material.cpp)
target_link_libraries(oe-tool PRIVATE oe::bake oe::vfs oe::codec oe::script oe::server oe::editor)
if(OE_BUILD_VIEWER)
  # Starts the renderer that draws a baked mod's menu pictures.
  target_link_libraries(oe-tool PRIVATE oe::drivers)
  target_compile_definitions(oe-tool PRIVATE OE_TOOL_PICTURES)
endif()
oe_set_warnings(oe-tool)

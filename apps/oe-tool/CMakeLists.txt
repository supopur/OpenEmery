add_executable(oe-tool main.cpp map_tile.cpp mod_bake.cpp scripts.cpp missions.cpp assets.cpp material.cpp)
target_link_libraries(oe-tool PRIVATE oe::bake oe::vfs oe::codec oe::script oe::server oe::editor)
oe_set_warnings(oe-tool)

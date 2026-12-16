add_executable(oe-tool main.cpp scripts.cpp assets.cpp)
target_link_libraries(oe-tool PRIVATE oe::vfs oe::codec oe::script oe::editor)
oe_set_warnings(oe-tool)

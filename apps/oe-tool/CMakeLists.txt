add_executable(oe-tool main.cpp)
target_link_libraries(oe-tool PRIVATE oe::vfs oe::codec)
oe_set_warnings(oe-tool)

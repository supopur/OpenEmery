add_executable(oe-tool main.cpp)
target_link_libraries(oe-tool PRIVATE oe::vfs)
oe_set_warnings(oe-tool)

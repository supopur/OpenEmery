add_executable(oe-sim main.cpp fire_tools.cpp)
target_link_libraries(oe-sim PRIVATE oe::vfs oe::codec oe::sim)
oe_set_warnings(oe-sim)

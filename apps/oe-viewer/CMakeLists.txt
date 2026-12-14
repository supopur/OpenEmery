find_package(Threads REQUIRED)
add_executable(oe-viewer main.cpp assets.cpp scene.cpp)
target_link_libraries(oe-viewer PRIVATE oe::vfs oe::codec oe::drivers Threads::Threads)
oe_set_warnings(oe-viewer)

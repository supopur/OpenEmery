find_package(Threads REQUIRED)
add_executable(oe-viewer main.cpp assets.cpp scene.cpp)
target_link_libraries(oe-viewer PRIVATE oe::vfs oe::codec oe::drivers Threads::Threads)
oe_set_warnings(oe-viewer)

# --audio (D-020).
target_sources(oe-viewer PRIVATE audio.cpp)
target_link_libraries(oe-viewer PRIVATE oe::audio)

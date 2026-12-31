# Loading game assets for drawing: files to CPU data on worker threads, then to the renderer
# (assets.hpp). Shared by oe-viewer and oe-editor. Needs the drivers, so it is built with them.
find_package(Threads REQUIRED)
add_library(oe_assets STATIC src/assets.cpp src/openings.cpp)
add_library(oe::assets ALIAS oe_assets)
target_include_directories(oe_assets PUBLIC include)
target_link_libraries(oe_assets PUBLIC oe::vfs oe::roads oe::codec oe::materials oe::drivers oe::render Threads::Threads)
oe_set_warnings(oe_assets)

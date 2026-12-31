add_library(oe_bake src/project.cpp src/usage.cpp src/convert.cpp src/pictures.cpp src/mod_bake.cpp)
add_library(oe::bake ALIAS oe_bake)
target_include_directories(oe_bake PUBLIC include)
# oe::net for the content digests of multiplayer, oe::script for preprocessed scripts, oe::render for
# the material rules and stored levels of detail.
target_link_libraries(oe_bake PRIVATE oe::editor oe::codec oe::vfs oe::net oe::script oe::render oe::materials)
oe_set_warnings(oe_bake)

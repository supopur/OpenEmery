# Materials made in the editor (docs/formats/native-material.md), without a GPU or an interface: their pictures
# become the three compressed textures the renderer draws, archives of pictures become materials, and
# the ball of the asset browser. Shared by the game, the editor, oe-tool and baking.
add_library(oe_materials STATIC src/convert.cpp src/ball.cpp src/import.cpp)
add_library(oe::materials ALIAS oe_materials)
target_include_directories(oe_materials PUBLIC include)
target_link_libraries(oe_materials PUBLIC oe::core oe::model oe::codec oe::render PRIVATE ZLIB::ZLIB)
oe_set_warnings(oe_materials)

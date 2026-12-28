# Roads (docs/editor.md "Roads"): from the network a mapper draws (oe/model/road.hpp) to its shape,
# its lanes and what the game drives on. No files, no GPU, no simulation: the editor and the map
# loading use the same code, so the preview is what the game gets.
add_library(oe_roads
  src/geometry.cpp
  src/lanes.cpp
  src/lane_link.cpp
    src/layout.cpp
  src/surfaces.cpp
  src/textures.cpp
  src/edit.cpp
  src/routes.cpp
  src/expand.cpp
  src/preview.cpp
)
add_library(oe::roads ALIAS oe_roads)
target_include_directories(oe_roads PUBLIC include)
target_link_libraries(oe_roads PUBLIC oe::core oe::model)
oe_set_warnings(oe_roads)

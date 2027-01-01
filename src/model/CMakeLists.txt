add_library(oe_model
  src/property_tree.cpp
  src/terrain_types.cpp
  src/water_surface.cpp
  src/fire_data.cpp
  src/ui.cpp
  src/light_convert.cpp
  src/freeplay.cpp
  src/dents.cpp
  src/key_settings.cpp
)
add_library(oe::model ALIAS oe_model)
target_include_directories(oe_model PUBLIC include)
target_link_libraries(oe_model PUBLIC oe::core)
oe_set_warnings(oe_model)

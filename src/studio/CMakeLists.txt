# Studio's films as data (docs/studio-plan.md "Projects"): clips, cameras, keys, titles, sounds, their
# evaluation at a moment, undo and the project file. No GPU, no window, no interface.
add_library(oe_studio
  src/curve.cpp
  src/project.cpp
  src/shake.cpp
  src/cinematic.cpp
  src/evaluate.cpp
  src/history.cpp
  src/file.cpp
  src/picture_sum.cpp
)
add_library(oe::studio ALIAS oe_studio)
target_include_directories(oe_studio PUBLIC include)
target_link_libraries(oe_studio PUBLIC oe::core oe::model oe::render PRIVATE oe::codec)
oe_set_warnings(oe_studio)

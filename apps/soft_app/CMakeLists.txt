# What the small windows without a GPU share (oe-bugsquasher and oe-setup). They carry their fonts and
# icons inside: they must also work when the installation is what is broken, or not there yet.
set(ui_data "${PROJECT_SOURCE_DIR}/data/engine/OpenEmery/UI")
set(embedded "${ui_data}/Fonts/SofiaSansSemiCondensed-Regular.ttf"
             "${ui_data}/Fonts/SofiaSansSemiCondensed-SemiBold.ttf"
             "${ui_data}/Fonts/SofiaSansExtraCondensed-Bold.ttf"
             "${ui_data}/icons.png")
set(embedded_source "${CMAKE_CURRENT_BINARY_DIR}/embedded.cpp")
add_custom_command(OUTPUT "${embedded_source}"
  COMMAND "${CMAKE_COMMAND}" "-DOUTPUT=${embedded_source}" "-DFILES=${embedded}"
          -P "${CMAKE_CURRENT_SOURCE_DIR}/Embed.cmake"
  DEPENDS ${embedded} Embed.cmake
  VERBATIM)
add_library(oe_soft_app STATIC soft_app.cpp assets.cpp "${embedded_source}")
add_library(oe::soft_app ALIAS oe_soft_app)
target_include_directories(oe_soft_app PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/.."
                                       PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(oe_soft_app PUBLIC oe::soft_window oe::ui PRIVATE oe::codec)
oe_set_warnings(oe_soft_app)

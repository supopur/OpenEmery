# The window after a crash (docs/crash-reports.md). It carries its fonts and icons inside: it must
# also work when the installation is what is broken.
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
add_executable(oe-bugsquasher main.cpp page.cpp assets.cpp "${embedded_source}")
target_include_directories(oe-bugsquasher PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(oe-bugsquasher PRIVATE oe::crash oe::soft_window oe::ui oe::codec)
oe_set_warnings(oe-bugsquasher)
if(WIN32)
  set_target_properties(oe-bugsquasher PROPERTIES WIN32_EXECUTABLE ON)
  if(MSVC)
    target_link_options(oe-bugsquasher PRIVATE /ENTRY:mainCRTStartup)
  endif()
endif()

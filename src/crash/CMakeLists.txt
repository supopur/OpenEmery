# Crash capture and crash reports (docs/crash-reports.md). No SDL, no GPU. The programs use crash.hpp;
# oe-bugsquasher, a process of its own, uses report.hpp.
add_library(oe_crash
  src/crash.cpp
  src/report.cpp
  src/script_errors.cpp
  src/send.cpp
  src/text.cpp
)
if(WIN32)
  target_sources(oe_crash PRIVATE src/capture_windows.cpp src/post_windows.cpp src/watch_windows.cpp)
  target_link_libraries(oe_crash PRIVATE dbghelp winhttp)
else()
  target_sources(oe_crash PRIVATE src/capture_posix.cpp src/post_posix.cpp src/watch_posix.cpp)
  target_link_libraries(oe_crash PRIVATE ${CMAKE_DL_LIBS})
endif()
add_library(oe::crash ALIAS oe_crash)
target_include_directories(oe_crash PUBLIC include)
target_link_libraries(oe_crash PUBLIC oe::core)
oe_set_warnings(oe_crash)

# The commit a report names, to find its symbols. A developer build knows it from its last configure.
execute_process(COMMAND git rev-parse --short=10 HEAD WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
  OUTPUT_VARIABLE commit OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
set_source_files_properties(src/crash.cpp PROPERTIES
  COMPILE_DEFINITIONS "OE_VERSION=\"${PROJECT_VERSION}\";OE_COMMIT=\"${commit}\"")

cmake_minimum_required(VERSION 3.25)
project(OpenEmery VERSION 0.0.1 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(OE_BUILD_TESTS "Build unit tests" ON)
option(OE_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)

include(FetchContent)
include(cmake/Warnings.cmake)
include(cmake/Dependencies.cmake)

add_subdirectory(src/core)
add_subdirectory(src/vfs)
add_subdirectory(src/model)
add_subdirectory(src/codec)
add_subdirectory(apps/oe-tool)

if(OE_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

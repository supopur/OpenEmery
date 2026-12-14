# Third-party dependencies. Prefer a system package; otherwise fetch a pinned version.

# zlib: needed to unwrap the original game's compressed container.
find_package(ZLIB QUIET)
if(NOT ZLIB_FOUND)
  message(STATUS "zlib not found on the system, fetching v1.3.1")
  set(ZLIB_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(zlib GIT_REPOSITORY https://github.com/madler/zlib.git GIT_TAG v1.3.1 GIT_SHALLOW TRUE)
  FetchContent_MakeAvailable(zlib)
  target_include_directories(zlibstatic INTERFACE ${zlib_SOURCE_DIR} ${zlib_BINARY_DIR})
  add_library(ZLIB::ZLIB ALIAS zlibstatic)
endif()

# doctest: unit tests.
if(OE_BUILD_TESTS)
  set(CMAKE_POLICY_VERSION_MINIMUM 3.10) # doctest's own CMakeLists asks for an older CMake
  FetchContent_Declare(doctest GIT_REPOSITORY https://github.com/doctest/doctest.git GIT_TAG v2.4.12 GIT_SHALLOW TRUE)
  FetchContent_MakeAvailable(doctest)
endif()

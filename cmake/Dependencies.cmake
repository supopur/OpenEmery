# Third-party dependencies. Prefer a system package; otherwise fetch a pinned version.

# zlib 1.3.1 and doctest declare very old minimum CMake versions, which CMake 4 rejects.
set(CMAKE_POLICY_VERSION_MINIMUM 3.10)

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

# pugixml: lenient XML parsing for the original game's XML files.
find_package(pugixml CONFIG QUIET)
if(NOT pugixml_FOUND)
  message(STATUS "pugixml not found on the system, fetching v1.14")
  set(PUGIXML_NO_EXCEPTIONS ON CACHE BOOL "" FORCE)
  FetchContent_Declare(pugixml GIT_REPOSITORY https://github.com/zeux/pugixml.git GIT_TAG v1.14 GIT_SHALLOW TRUE)
  FetchContent_MakeAvailable(pugixml)
endif()

# doctest: unit tests.
if(OE_BUILD_TESTS)
  FetchContent_Declare(doctest GIT_REPOSITORY https://github.com/doctest/doctest.git GIT_TAG v2.4.12 GIT_SHALLOW TRUE SYSTEM)
  FetchContent_MakeAvailable(doctest)
endif()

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

# stb_image / stb_image_write (public domain or MIT): PNG, JPEG, TGA and BMP textures
# that mods ship, and PNG screenshots. stb_vorbis: Ogg Vorbis sounds (D-020).
# Header-only; one translation unit compiles each.
find_path(OE_STB_INCLUDE_DIR stb_image.h PATH_SUFFIXES stb)
if(OE_STB_INCLUDE_DIR AND EXISTS "${OE_STB_INCLUDE_DIR}/stb_image_write.h"
   AND EXISTS "${OE_STB_INCLUDE_DIR}/stb_vorbis.c")
  add_library(oe_stb INTERFACE)
  target_include_directories(oe_stb SYSTEM INTERFACE "${OE_STB_INCLUDE_DIR}")
else()
  message(STATUS "stb not found on the system, fetching commit 2186693")
  FetchContent_Declare(stb
    URL https://github.com/nothings/stb/archive/21866938dc8288aec83f31bb02e655a0d3847cd7.tar.gz
    URL_HASH SHA256=53acae7521c3456309e5ca44a738819040e2c458b1a8e808d2950abbea5e146c)
  FetchContent_MakeAvailable(stb)
  add_library(oe_stb INTERFACE)
  target_include_directories(oe_stb SYSTEM INTERFACE "${stb_SOURCE_DIR}")
endif()
add_library(oe::stb ALIAS oe_stb)

# SDL3: window, input and GPU (SDL_GPU: Metal, Vulkan, D3D12). Only the viewer needs it.
if(OE_BUILD_VIEWER)
  find_package(SDL3 3.2 CONFIG QUIET COMPONENTS SDL3)
  if(NOT SDL3_FOUND)
    message(STATUS "SDL3 not found on the system, fetching 3.4.16")
    set(SDL_SHARED OFF CACHE BOOL "" FORCE)
    set(SDL_STATIC ON CACHE BOOL "" FORCE)
    set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
    set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(SDL_TESTS OFF CACHE BOOL "" FORCE)
    set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(SDL3
      URL https://github.com/libsdl-org/SDL/releases/download/release-3.4.16/SDL3-3.4.16.tar.gz
      URL_HASH SHA256=7322236cd12090c3eb40b9728be4d49c76f66ad17d04369584d4ecad5cf77c68
      SYSTEM)
    FetchContent_MakeAvailable(SDL3)
  endif()
endif()

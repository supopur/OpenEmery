# Third-party dependencies. Prefer a system package; otherwise fetch a pinned version.

# zlib 1.3.1 and doctest declare very old minimum CMake versions, which CMake 4 rejects.
set(CMAKE_POLICY_VERSION_MINIMUM 3.10)

# Use the same Unicode tables for filesystem keys and multiplayer on every platform (D-144).
set(UTF8PROC_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(utf8proc
  URL https://codeload.github.com/JuliaStrings/utf8proc/tar.gz/refs/tags/v2.11.3
  URL_HASH SHA256=abfed50b6d4da51345713661370290f4f4747263ee73dc90356299dfc7990c78
  SYSTEM)
FetchContent_MakeAvailable(utf8proc)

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

# toml++ (MIT, header-only): parses the editor's native text files (D-097). Writing is our own
# canonical writer (codec/native), so that saved files are stable.
find_package(tomlplusplus 3.4 CONFIG QUIET)
if(NOT tomlplusplus_FOUND)
  message(STATUS "toml++ not found on the system, fetching v3.4.0")
  FetchContent_Declare(tomlplusplus
    URL https://github.com/marzer/tomlplusplus/archive/refs/tags/v3.4.0.tar.gz
    URL_HASH SHA256=8517f65938a4faae9ccf8ebb36631a38c1cadfb5efa85d9a72e15b9e97d25155
    SYSTEM)
  FetchContent_MakeAvailable(tomlplusplus)
endif()

# doctest: unit tests.
if(OE_BUILD_TESTS)
  FetchContent_Declare(doctest GIT_REPOSITORY https://github.com/doctest/doctest.git GIT_TAG v2.4.12 GIT_SHALLOW TRUE SYSTEM)
  FetchContent_MakeAvailable(doctest)
endif()

# stb_image / stb_image_write (public domain or MIT): PNG, JPEG, TGA and BMP textures
# that mods ship, and PNG screenshots. stb_vorbis: Ogg Vorbis sounds (D-020). stb_dxt: the BC1
# encoder of `oe-tool floor-import` (D-127). Header-only; one translation unit compiles each.
find_path(OE_STB_INCLUDE_DIR stb_image.h PATH_SUFFIXES stb)
if(OE_STB_INCLUDE_DIR AND EXISTS "${OE_STB_INCLUDE_DIR}/stb_image_write.h"
   AND EXISTS "${OE_STB_INCLUDE_DIR}/stb_vorbis.c" AND EXISTS "${OE_STB_INCLUDE_DIR}/stb_dxt.h")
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
  if(SDL3_FOUND AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(WARNING "Using the system's SDL3 ${SDL3_VERSION}, which lacks our two Vulkan speed-ups "
                    "(cmake/PatchSdl.cmake). For full speed configure with "
                    "-DCMAKE_DISABLE_FIND_PACKAGE_SDL3=ON, which builds SDL with them.")
  endif()
  if(NOT SDL3_FOUND)
    # In the command below, so that a build folder made before a change of the patch applies it.
    file(SHA256 ${CMAKE_CURRENT_LIST_DIR}/PatchSdl.cmake OE_SDL_PATCH)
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
      PATCH_COMMAND ${CMAKE_COMMAND} -DSOURCE_DIR=<SOURCE_DIR> -DPATCH=${OE_SDL_PATCH}
                    -P ${CMAKE_CURRENT_LIST_DIR}/PatchSdl.cmake
      SYSTEM)
    FetchContent_MakeAvailable(SDL3)
  endif()

  # Dear ImGui: oe-editor's user interface (D-097) and the debug overlay in oe-viewer (D-086).
  # The `docking` branch at its v1.92.9-docking tag: master plus docking, which only it has.
  FetchContent_Declare(imgui
    URL https://github.com/ocornut/imgui/archive/9b4eb24cee2071e61dc1f9ef3e5228097cdde720.tar.gz
    URL_HASH SHA256=7af17518117f40103be7c2b68312a496e7dc3e1de6d3ce985df36c612fb05506
    SYSTEM)
  FetchContent_MakeAvailable(imgui)
  add_library(oe_imgui STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_sdlgpu3.cpp
  )
  target_include_directories(oe_imgui SYSTEM PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
  target_link_libraries(oe_imgui PRIVATE SDL3::SDL3)
endif()

# Vulkan headers (Apache-2.0): the ray query backend of src/drivers (D-154). Headers only; the
# loader is opened at run time.
if(OE_BUILD_VIEWER AND OE_RAY_TRACING AND NOT APPLE)
  find_package(VulkanHeaders 1.3.296 CONFIG QUIET)
  if(NOT TARGET Vulkan::Headers)
    set(VULKAN_HEADERS_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
    set(VULKAN_HEADERS_ENABLE_TESTS OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(vulkan_headers
      URL https://codeload.github.com/KhronosGroup/Vulkan-Headers/tar.gz/refs/tags/v1.3.296
      URL_HASH SHA256=e204e0b3c19f622d197df945737f5db913d6621830999b8578d34e80a7c90585
      SYSTEM)
    FetchContent_MakeAvailable(vulkan_headers)
  endif()
endif()

# Jolt Physics (MIT): rigid bodies for the simulation (D-082). Only src/sim links it. System
# package if present, otherwise a pinned release built as a static library. No system package
# is assumed to match our build options (single precision, no RTTI/exceptions, SSE4.2 only),
# so a found package must be built that way too (Jolt checks it at compile time through
# JPH_* defines it exports).
find_package(Jolt 5.3 CONFIG QUIET)
if(NOT Jolt_FOUND)
  message(STATUS "Jolt not found on the system, fetching v5.5.0")
  set(TARGET_UNIT_TESTS OFF CACHE BOOL "" FORCE)
  set(TARGET_HELLO_WORLD OFF CACHE BOOL "" FORCE)
  set(TARGET_PERFORMANCE_TEST OFF CACHE BOOL "" FORCE)
  set(TARGET_SAMPLES OFF CACHE BOOL "" FORCE)
  set(TARGET_VIEWER OFF CACHE BOOL "" FORCE)
  set(ENABLE_ALL_WARNINGS OFF CACHE BOOL "" FORCE)
  set(INTERPROCEDURAL_OPTIMIZATION OFF CACHE BOOL "" FORCE)
  set(OVERRIDE_CXX_FLAGS OFF CACHE BOOL "" FORCE)
  set(ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
  set(USE_ASSERTS OFF CACHE BOOL "" FORCE)
  set(ENABLE_OBJECT_STREAM OFF CACHE BOOL "" FORCE)
  set(DEBUG_RENDERER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "" FORCE)
  set(PROFILER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "" FORCE)
  set(FLOATING_POINT_EXCEPTIONS_ENABLED OFF CACHE BOOL "" FORCE)
  set(CROSS_PLATFORM_DETERMINISTIC OFF CACHE BOOL "" FORCE)
  # Jolt adds /Zi or -g on its own, over our choice (cmake/DebugInfo.cmake).
  if(OE_DEBUG_INFO STREQUAL "lines" OR (MSVC AND CMAKE_BUILD_TYPE STREQUAL "Debug"))
    set(GENERATE_DEBUG_SYMBOLS OFF CACHE BOOL "" FORCE)
  endif()
  set(USE_STATIC_MSVC_RUNTIME_LIBRARY OFF CACHE BOOL "" FORCE)
  # Portable x86-64: SSE4.2 only. AVX2 is a later, runtime-detected option.
  set(USE_AVX OFF CACHE BOOL "" FORCE)
  set(USE_AVX2 OFF CACHE BOOL "" FORCE)
  set(USE_AVX512 OFF CACHE BOOL "" FORCE)
  set(USE_F16C OFF CACHE BOOL "" FORCE)
  set(USE_FMADD OFF CACHE BOOL "" FORCE)
  set(USE_LZCNT OFF CACHE BOOL "" FORCE)
  set(USE_TZCNT OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(JoltPhysics
    URL https://github.com/jrouwe/JoltPhysics/archive/refs/tags/v5.5.0.tar.gz
    URL_HASH SHA256=3dae862a32c9092fca5b17f8e5d32cd57e035d30c3145c00040f13ca58a866df
    SOURCE_SUBDIR Build
    SYSTEM)
  FetchContent_MakeAvailable(JoltPhysics)
  # A precompiled header differs from one build folder to the next, so ccache never hits the
  # files that use it (check builds share the cache between folders, cmake/DebugInfo.cmake).
  if(MSVC AND OE_CCACHE AND OE_DEBUG_INFO STREQUAL "lines")
    set_target_properties(Jolt PROPERTIES DISABLE_PRECOMPILE_HEADERS ON)
  endif()
  # Include Jolt's headers as system headers: they do not pass our warning flags.
  get_target_property(_oe_jolt_inc Jolt INTERFACE_INCLUDE_DIRECTORIES)
  set_target_properties(Jolt PROPERTIES INTERFACE_INCLUDE_DIRECTORIES "")
  target_include_directories(Jolt SYSTEM INTERFACE ${_oe_jolt_inc})
endif()

# Recast Navigation (zlib, D-146). Skip the upstream project and build just the two
# core libraries. Detour's reference width and filter ABI must match in oe_sim.
FetchContent_Declare(recastnavigation
  URL https://github.com/recastnavigation/recastnavigation/archive/refs/tags/v1.6.0.tar.gz
  URL_HASH SHA256=d48ca0121962fa0639502c0f56c4e3ae72f98e55d88727225444f500775c0074
  SOURCE_SUBDIR Recast/Source)
FetchContent_MakeAvailable(recastnavigation)
file(GLOB _oe_recast_sources
  "${recastnavigation_SOURCE_DIR}/Recast/Source/*.cpp"
  "${recastnavigation_SOURCE_DIR}/Detour/Source/*.cpp")
add_library(oe_recast STATIC ${_oe_recast_sources})
target_include_directories(oe_recast SYSTEM PUBLIC
  "${recastnavigation_SOURCE_DIR}/Recast/Include"
  "${recastnavigation_SOURCE_DIR}/Detour/Include")
target_compile_definitions(oe_recast PUBLIC DT_POLYREF64 DT_VIRTUAL_QUERYFILTER)
if(NOT MSVC)
  target_compile_options(oe_recast PRIVATE -ffp-contract=off)
endif()
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  # Detour 1.6 clears dtMeshTile storage with memset despite its private copy constructor.
  include(CheckCXXCompilerFlag)
  check_cxx_compiler_flag("-Wnontrivial-memcall" OE_HAS_NONTRIVIAL_MEMCALL)
  if(OE_HAS_NONTRIVIAL_MEMCALL)
    set_source_files_properties("${recastnavigation_SOURCE_DIR}/Detour/Source/DetourNavMesh.cpp"
      PROPERTIES COMPILE_OPTIONS -Wno-nontrivial-memcall)
  endif()
endif()

# cgltf 1.14 (MIT, single C header, parse only): glTF 2.0 import (D-118). Our own code wraps it
# (codec/gltf), so that bad files give an error and never a crash.
find_path(OE_CGLTF_INCLUDE_DIR cgltf.h PATH_SUFFIXES cgltf)
if(OE_CGLTF_INCLUDE_DIR)
  add_library(oe_cgltf INTERFACE)
  target_include_directories(oe_cgltf SYSTEM INTERFACE "${OE_CGLTF_INCLUDE_DIR}")
else()
  message(STATUS "cgltf not found on the system, fetching v1.14")
  FetchContent_Declare(cgltf
    URL https://github.com/jkuhlmann/cgltf/archive/refs/tags/v1.14.tar.gz
    URL_HASH SHA256=2f3c97a6b989943f50e7d7f228688f6558fe37b1411c13a350e3560d061707d8)
  FetchContent_MakeAvailable(cgltf)
  add_library(oe_cgltf INTERFACE)
  target_include_directories(oe_cgltf SYSTEM INTERFACE "${cgltf_SOURCE_DIR}")
endif()
add_library(oe::cgltf ALIAS oe_cgltf)

# pl_mpeg (MIT, single C header): demuxes the original's MPEG-1 system streams (`.mpg`: the supervisor
# window's clips, D-002) and decodes their MPEG-1 video. minimp3 (CC0, single C header): decodes their
# sound, MPEG audio Layer I, II and III; pl_mpeg decodes only Layer II, and BFERF's clips carry Layer III
# (D-137). No releases or tags: pinned to a commit. Our own code wraps both (codec/video), so that bad
# files give an error and never a crash. One translation unit compiles each (src/codec/src/video).
find_path(OE_PL_MPEG_INCLUDE_DIR pl_mpeg.h PATH_SUFFIXES pl_mpeg)
if(OE_PL_MPEG_INCLUDE_DIR)
  add_library(oe_pl_mpeg INTERFACE)
  target_include_directories(oe_pl_mpeg SYSTEM INTERFACE "${OE_PL_MPEG_INCLUDE_DIR}")
else()
  message(STATUS "pl_mpeg not found on the system, fetching commit c871f2b")
  FetchContent_Declare(pl_mpeg
    GIT_REPOSITORY https://github.com/phoboslab/pl_mpeg.git
    GIT_TAG c871f2be022ece7ef4f64230b4fb8e1fb9eb6023
    SOURCE_SUBDIR oe-header-only) # no such folder: the header only, none of the repository's CMake
  FetchContent_MakeAvailable(pl_mpeg)
  add_library(oe_pl_mpeg INTERFACE)
  target_include_directories(oe_pl_mpeg SYSTEM INTERFACE "${pl_mpeg_SOURCE_DIR}")
endif()
add_library(oe::pl_mpeg ALIAS oe_pl_mpeg)

find_path(OE_MINIMP3_INCLUDE_DIR minimp3.h PATH_SUFFIXES minimp3)
if(OE_MINIMP3_INCLUDE_DIR)
  add_library(oe_minimp3 INTERFACE)
  target_include_directories(oe_minimp3 SYSTEM INTERFACE "${OE_MINIMP3_INCLUDE_DIR}")
else()
  message(STATUS "minimp3 not found on the system, fetching commit 1e6bba1")
  FetchContent_Declare(minimp3
    GIT_REPOSITORY https://github.com/lieff/minimp3.git
    GIT_TAG 1e6bba12c4e0a9dbe6f6df3f2b63948afd408a13
    SOURCE_SUBDIR oe-header-only)
  FetchContent_MakeAvailable(minimp3)
  add_library(oe_minimp3 INTERFACE)
  target_include_directories(oe_minimp3 SYSTEM INTERFACE "${minimp3_SOURCE_DIR}")
endif()
add_library(oe::minimp3 ALIAS oe_minimp3)

# LAN multiplayer (D-138). Only the transport includes Beast or the TLS headers.
find_package(Boost 1.86 CONFIG QUIET COMPONENTS beast)
if(NOT TARGET Boost::beast)
  set(BOOST_INCLUDE_LIBRARIES beast)
  set(BOOST_BEAST_BUILD_TESTS OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(boost SYSTEM
    URL https://github.com/boostorg/boost/releases/download/boost-1.90.0/boost-1.90.0-cmake.tar.xz
    URL_HASH SHA256=aca59f889f0f32028ad88ba6764582b63c916ce5f77b31289ad19421a96c555f)
  FetchContent_MakeAvailable(boost)
endif()

find_package(OpenSSL 3 QUIET)
if(NOT OpenSSL_FOUND AND NOT OPENSSL_FOUND)
  set(LIBRESSL_APPS OFF CACHE BOOL "" FORCE)
  set(LIBRESSL_TESTS OFF CACHE BOOL "" FORCE)
  set(LIBRESSL_SKIP_INSTALL ON CACHE BOOL "" FORCE)
  FetchContent_Declare(libressl SYSTEM
    URL https://cdn.openbsd.org/pub/OpenBSD/LibreSSL/libressl-4.4.1.tar.gz
    URL_HASH SHA256=290cdf1b53c086255dc302f118b98602a444e9ae6d11e9bfdd8c9b1b60aa3a22)
  FetchContent_MakeAvailable(libressl)
  add_library(OpenSSL::SSL ALIAS ssl)
endif()

# mjansson/mdns is a single public-domain header. Do not build its example program.
find_path(OE_MDNS_INCLUDE_DIR mdns.h)
if(NOT OE_MDNS_INCLUDE_DIR)
  FetchContent_Declare(mdns
    URL https://codeload.github.com/mjansson/mdns/tar.gz/a569c4759bd47e0f2a7bfc4d4c19620445782806
    URL_HASH SHA256=8a82a92bb025f3abcfb18e666c388aabc4730da3ba116b412d5c0ead466d33be
    SOURCE_SUBDIR header-only)
  FetchContent_MakeAvailable(mdns)
  set(OE_MDNS_INCLUDE_DIR "${mdns_SOURCE_DIR}")
endif()

find_package(Threads REQUIRED)

# HTML interfaces of mods (D-188). Only src/webui includes these three.
# FreeType (FTL): glyphs for RmlUi. Always our own static build: the system's pulls in PNG, Brotli
# and HarfBuzz, which nothing here needs.
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
foreach(part ZLIB BZIP2 PNG HARFBUZZ BROTLI)
  set(FT_DISABLE_${part} ON CACHE BOOL "" FORCE)
endforeach()
set(SKIP_INSTALL_ALL ON)
FetchContent_Declare(Freetype
  URL https://github.com/freetype/freetype/archive/refs/tags/VER-2-14-3.tar.gz
  URL_HASH SHA256=dc49de6b01a266eef4876a4dd34d9842c475d3e28ff2eff63bd2fb760ab56261
  SYSTEM OVERRIDE_FIND_PACKAGE)
FetchContent_MakeAvailable(Freetype)
if(NOT TARGET Freetype::Freetype)
  add_library(Freetype::Freetype ALIAS freetype)
endif()

# RmlUi (MIT): lays out and paints HTML and CSS-like documents into triangles.
set(RMLUI_PRECOMPILED_HEADERS OFF CACHE BOOL "" FORCE)
set(RMLUI_COMPILER_OPTIONS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(RmlUi
  URL https://github.com/mikke89/RmlUi/archive/refs/tags/6.3.tar.gz
  URL_HASH SHA256=d977298bb6147610e5984d5db85ddf284020d655a8713913f6982074f1dbdede
  PATCH_COMMAND ${CMAKE_COMMAND} -DREVISION=2 -P ${CMAKE_CURRENT_LIST_DIR}/PatchRmlUi.cmake
  SYSTEM)
FetchContent_MakeAvailable(RmlUi)
# CSS grid, our addition (D-193). Part of RmlUi's library, whose own files call it.
target_sources(rmlui_core PRIVATE "${PROJECT_SOURCE_DIR}/src/webui/rmlui/GridFormattingContext.cpp")
target_include_directories(rmlui_core PRIVATE "${PROJECT_SOURCE_DIR}/src/webui/rmlui"
  "${rmlui_SOURCE_DIR}/Source/Core/Layout" "${rmlui_SOURCE_DIR}/Include")

# LunaSVG with its PlutoVG (MIT): oe-editor's icons, which are SVG files (D-191). It reads the <style>
# classes that Illustrator writes.
if(OE_BUILD_VIEWER AND OE_BUILD_EDITOR)
  set(LUNASVG_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
  set(LUNASVG_DISABLE_LOAD_SYSTEM_FONTS ON CACHE BOOL "" FORCE)
  FetchContent_Declare(lunasvg
    URL https://github.com/sammycage/lunasvg/archive/refs/tags/v3.5.0.tar.gz
    URL_HASH SHA256=1abf1472ee6c4d19797916e8cc3c2e4b628e0d81178ffac60bdb0d457e32c690
    SYSTEM)
  FetchContent_MakeAvailable(lunasvg)
endif()

# QuickJS-ng (MIT): the pages' JavaScript. The engine alone, without its files, processes and
# threads (quickjs-libc).
FetchContent_Declare(quickjs
  URL https://github.com/quickjs-ng/quickjs/archive/refs/tags/v0.19.0.tar.gz
  URL_HASH SHA256=99e20b45dc75293abad3a795957de1a5302e16bdbc707c93550aaf20c9891baf
  SOURCE_SUBDIR oe-library-only)
FetchContent_MakeAvailable(quickjs)
add_library(oe_quickjs STATIC
  "${quickjs_SOURCE_DIR}/dtoa.c" "${quickjs_SOURCE_DIR}/libregexp.c"
  "${quickjs_SOURCE_DIR}/libunicode.c" "${quickjs_SOURCE_DIR}/quickjs.c")
target_include_directories(oe_quickjs SYSTEM PUBLIC "${quickjs_SOURCE_DIR}")
target_compile_definitions(oe_quickjs PRIVATE _GNU_SOURCE $<$<PLATFORM_ID:Windows>:WIN32_LEAN_AND_MEAN>
  $<$<PLATFORM_ID:Windows>:_WIN32_WINNT=0x0601>)
set_target_properties(oe_quickjs PROPERTIES C_STANDARD 11)
if(MSVC)
  target_compile_options(oe_quickjs PRIVATE /experimental:c11atomics /w)
else()
  target_compile_options(oe_quickjs PRIVATE -w -funsigned-char)
  target_link_libraries(oe_quickjs PRIVATE m Threads::Threads)
endif()

# Material maps (D-198). bc7enc_rdo (MIT or public domain): the BC7 encoder and, in rgbcx, the BC5 one.
# bcdec (MIT or public domain, one header): decodes both for pictures the processor looks at. No
# releases: pinned to a commit. Only codec/image includes them. The encoder is optimised in every
# build: a debug one would take minutes for a material.
FetchContent_Declare(bc7enc
  URL https://github.com/richgel999/bc7enc_rdo/archive/b9438627eef73a1157e84201b6fa6eb2ffd6d9f0.tar.gz
  URL_HASH SHA256=bbb33d1dbb6178a3a2c044956c3cc0b8ea9fc2f2903824379dd86f87d53b64c6
  SOURCE_SUBDIR oe-library-only)
FetchContent_Declare(bcdec
  URL https://github.com/iOrange/bcdec/archive/80859ed3b7afb1c527a2a99d70c61457bea72d0c.tar.gz
  URL_HASH SHA256=c54b589fd1db768994c8bb4bbe9dbd658fb9401ce56cb7a1c544cb1ca2c0a033
  SOURCE_SUBDIR oe-header-only)
# OpenEXRCore (BSD-3), the C part of OpenEXR alone, with libdeflate (MIT) which it needs: reads EXR
# pictures, DWAA included. Its own CMake would bring Imath and the C++ libraries, which it does not need.
FetchContent_Declare(openexr
  URL https://github.com/AcademySoftwareFoundation/openexr/archive/refs/tags/v3.3.9.tar.gz
  URL_HASH SHA256=733221f30175434534bcb1070e6f6d0c66880ccede79c1de77de3dbea3f8c198
  SOURCE_SUBDIR oe-library-only)
FetchContent_Declare(libdeflate
  URL https://github.com/ebiggers/libdeflate/archive/refs/tags/v1.22.tar.gz
  URL_HASH SHA256=7f343c7bf2ba46e774d8a632bf073235e1fd27723ef0a12a90f8947b7fe851d6
  SOURCE_SUBDIR oe-library-only)
FetchContent_MakeAvailable(bc7enc bcdec openexr libdeflate)

add_library(oe_bc STATIC "${bc7enc_SOURCE_DIR}/bc7enc.cpp" "${bc7enc_SOURCE_DIR}/rgbcx.cpp")
target_include_directories(oe_bc SYSTEM PUBLIC "${bc7enc_SOURCE_DIR}" "${bcdec_SOURCE_DIR}")

file(GLOB _oe_exr_sources "${openexr_SOURCE_DIR}/src/lib/OpenEXRCore/*.c")
file(GLOB _oe_deflate_sources "${libdeflate_SOURCE_DIR}/lib/*.c" "${libdeflate_SOURCE_DIR}/lib/arm/*.c"
  "${libdeflate_SOURCE_DIR}/lib/x86/*.c")
add_library(oe_exr STATIC ${_oe_exr_sources} ${_oe_deflate_sources})
target_include_directories(oe_exr SYSTEM PUBLIC "${CMAKE_CURRENT_LIST_DIR}/openexr"
  "${openexr_SOURCE_DIR}/src/lib/OpenEXRCore" "${libdeflate_SOURCE_DIR}")

foreach(target oe_bc oe_exr)
  set_target_properties(${target} PROPERTIES C_STANDARD 11)
  if(MSVC)
    # /RTC1 of a debug build does not go with optimising.
    target_compile_options(${target} PRIVATE /w $<$<CONFIG:Debug>:/O2 /RTC->)
  else()
    target_compile_options(${target} PRIVATE -w $<$<CONFIG:Debug>:-O2>)
  endif()
  if(UNIX)
    target_link_libraries(${target} PRIVATE m)
  endif()
endforeach()

# CINT 5.18 (MIT, Copyright 2006 Masaharu Goto) as a static library for the legacy
# script host (src/script). Third-party code from 1995-2010: it is compiled as
# gnu89 / gnu++98 where the compiler offers those, with its own warnings off and
# without sanitizers. Only src/script includes its headers. See README.md.

file(GLOB OE_CINT_C_SOURCES CONFIGURE_DEPENDS src/*.c)
file(GLOB OE_CINT_CXX_SOURCES CONFIGURE_DEPENDS src/*.cxx)
list(APPEND OE_CINT_C_SOURCES
  src/config/strlcpy.c
  src/config/strlcat.c
  src/config/snprintf.c
  main/G__setup.c)
list(APPEND OE_CINT_CXX_SOURCES
  src/dict/Apiif.cxx
  src/dict/stdstrct.cxx
  src/dict/fakestrm.cxx)
if(WIN32)
  list(APPEND OE_CINT_CXX_SOURCES src/config/winnt.cxx)
endif()

add_library(oe_cint STATIC ${OE_CINT_C_SOURCES} ${OE_CINT_CXX_SOURCES})
add_library(oe::cint ALIAS oe_cint)
# SYSTEM: CINT's headers do not pass our warning flags; users see them as system headers.
target_include_directories(oe_cint
  SYSTEM INTERFACE inc)
target_include_directories(oe_cint
  PRIVATE inc src src/dict src/config)
set_target_properties(oe_cint PROPERTIES
  C_STANDARD 90 C_EXTENSIONS ON
  CXX_STANDARD 98 CXX_EXTENSIONS ON CXX_STANDARD_REQUIRED OFF
  POSITION_INDEPENDENT_CODE ON)

# Macros that CINT's configure script would set. Users of the headers need the same
# ones, because they change struct layouts in G__ci.h.
set(OE_CINT_DEFINES
  G__HAVE_CONFIG G__NOMAKEINFO G__SHAREDLIB G__ANSI G__ERRORCALLBACK G__SIGNEDCHAR
  G__NEWSTDHEADER G__CINT_VER6 G__NATIVELONGLONG G__P2FCAST G__STD_EXCEPTION)
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
  list(APPEND OE_CINT_DEFINES G__64BIT)
endif()
if(WIN32)
  list(APPEND OE_CINT_DEFINES G__WIN32 _CRT_SECURE_NO_DEPRECATE=1 _CRT_SECURE_NO_WARNINGS
       _CRT_NONSTDC_NO_WARNINGS)
else()
  list(APPEND OE_CINT_DEFINES G__OSFDLL)
  if(APPLE)
    list(APPEND OE_CINT_DEFINES G__MACOSX__ G__APPLE)
  endif()
endif()
target_compile_definitions(oe_cint PUBLIC ${OE_CINT_DEFINES})
target_compile_definitions(oe_cint PRIVATE G__CINTBODY)

if(MSVC)
  target_compile_options(oe_cint PRIVATE /w /EHsc /bigobj)
  # As upstream: newer MSVC optimizers miscompile this file.
  set_source_files_properties(src/g__cfunc.c PROPERTIES COMPILE_OPTIONS /Od)
else()
  target_compile_options(oe_cint PRIVATE -w -fsigned-char -fno-common)
  # The sanitizer presets instrument everything; CINT itself is not ours to fix
  # (it relies on unaligned and out-of-range tricks), so it is built without them.
  target_compile_options(oe_cint PRIVATE -fno-sanitize=all)
endif()

if(UNIX)
  find_library(OE_CINT_LIBM m)
  if(OE_CINT_LIBM)
    target_link_libraries(oe_cint PUBLIC ${OE_CINT_LIBM})
  endif()
  target_link_libraries(oe_cint PUBLIC ${CMAKE_DL_LIBS})
endif()

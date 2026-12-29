# Debug information, for the whole build: applies to everything configured after it,
# third-party code included.
#
# MSVC: debug information goes into the object files (/Z7), not through mspdbsrv into a
# shared PDB (/Zi): parallel compiles do not wait for each other, and a compiler cache can
# store the objects.
#
# OE_DEBUG_INFO=lines: the least debug information a Debug build can carry, for builds that
# only check that the code compiles and the tests pass (the `check` preset).
# - Clang: -gline-tables-only, GCC: -g1. Backtraces and sanitizer reports keep file and line.
# - MSVC has no line-only format: no debug information and no PDB. Failing tests still
#   report file and line (doctest does that itself). To step through code in a debugger,
#   use the `dev` preset. Incremental linking stays on, for a fast rebuild after a change.
if(NOT OE_DEBUG_INFO MATCHES "^(full|lines)$")
  message(FATAL_ERROR "OE_DEBUG_INFO must be 'full' or 'lines', not '${OE_DEBUG_INFO}'")
endif()

if(MSVC)
  set(CMAKE_POLICY_DEFAULT_CMP0141 NEW) # for dependencies with an old minimum version
  if(OE_DEBUG_INFO STREQUAL "lines")
    set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "")
    set(CMAKE_EXE_LINKER_FLAGS_DEBUG "/INCREMENTAL")
    set(CMAKE_SHARED_LINKER_FLAGS_DEBUG "/INCREMENTAL")
    set(CMAKE_MODULE_LINKER_FLAGS_DEBUG "/INCREMENTAL")
    # ccache hashes the build folder (hash_dir), so another folder never hits. A check build
    # has no debug info to hold paths, so let folders share the cache. __FILE__ in a shared
    # object may then name the folder that compiled it first.
    if(OE_CCACHE)
      foreach(lang C CXX)
        if(CMAKE_${lang}_COMPILER_LAUNCHER STREQUAL OE_CCACHE)
          list(APPEND CMAKE_${lang}_COMPILER_LAUNCHER hash_dir=false)
        endif()
      endforeach()
    endif()
  else()
    set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")
  endif()
elseif(OE_DEBUG_INFO STREQUAL "lines")
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    set(CMAKE_C_FLAGS_DEBUG "-gline-tables-only")
    set(CMAKE_CXX_FLAGS_DEBUG "-gline-tables-only")
  else()
    set(CMAKE_C_FLAGS_DEBUG "-g1")
    set(CMAKE_CXX_FLAGS_DEBUG "-g1")
  endif()
endif()

# Release builds that go to players keep symbols beside the program (docs/crash-reports.md "Symbols"): a
# crash report names places in it, and only the symbols of that very build turn them into lines.
option(OE_RELEASE_SYMBOLS "Line information in Release builds" OFF)
if(OE_RELEASE_SYMBOLS OR OE_WINDOWS_PREVIEW OR OE_MACOS_PREVIEW)
  if(MSVC)
    set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT Embedded)
    string(APPEND CMAKE_EXE_LINKER_FLAGS_RELEASE " /DEBUG /OPT:REF /OPT:ICF /INCREMENTAL:NO")
  elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    string(APPEND CMAKE_C_FLAGS_RELEASE " -gline-tables-only")
    string(APPEND CMAKE_CXX_FLAGS_RELEASE " -gline-tables-only")
  else()
    string(APPEND CMAKE_C_FLAGS_RELEASE " -g1")
    string(APPEND CMAKE_CXX_FLAGS_RELEASE " -g1")
  endif()
endif()

# Debug information, for the whole build: applies to everything configured after it,
# third-party code included.
#
# MSVC: debug information goes into the object files (/Z7), not through mspdbsrv into a
# shared PDB (/Zi): parallel compiles do not wait for each other, and a compiler cache can
# store the objects.
if(MSVC)
  set(CMAKE_POLICY_DEFAULT_CMP0141 NEW) # for dependencies with an old minimum version
  set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")
endif()

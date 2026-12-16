# cmake -D TEST_DIR=<build tests folder> -P CheckTestNames.cmake
# Fails when two test executables have a test case of the same name: CTest would list both,
# but set the properties of only one. Reads the name lists that DiscoverDoctestScript.cmake
# wrote, so it sees the modules that have been built.

cmake_policy(SET CMP0057 NEW) # IN_LIST
file(GLOB files "${TEST_DIR}/*_discovered_tests.cmake.names")
if(NOT files)
  message(FATAL_ERROR "No test name lists in '${TEST_DIR}'")
endif()
set(seen "")
set(duplicates "")
foreach(file IN LISTS files)
  # The lines have no ';', '[' or ']' left (escaped by the writer), so they make a CMake list.
  file(READ "${file}" text)
  string(REPLACE "\n" ";" names "${text}")
  foreach(name IN LISTS names)
    if(name IN_LIST seen)
      string(APPEND duplicates "\n  ${name} (again in ${file})")
    elseif(NOT name STREQUAL "")
      list(APPEND seen "${name}")
    endif()
  endforeach()
endforeach()
if(duplicates)
  message(FATAL_ERROR "Test names must be unique across modules:${duplicates}")
endif()

# Registers every doctest test case of a test executable as its own CTest test, so
# `ctest -j` runs them in separate processes on all cores. Used instead of doctest's own
# doctest_discover_tests, which breaks on test names with ';' (they would silently never
# run) and misses tests that are skipped at registration time when OE_GAME_DIR is unset.
#
#   oe_discover_doctest(<target>)
#
# After each build of <target> a script (DiscoverDoctestScript.cmake) lists the test cases
# with `--list-test-cases --no-skip` and writes the add_test() calls to a file that CTest
# includes. Tests that need game data are listed too: without OE_GAME_DIR they skip
# themselves at registration, doctest runs 0 test cases, and CTest reports them as
# "Skipped" (SKIP_REGULAR_EXPRESSION) instead of passed.
function(oe_discover_doctest TARGET)
  set(tests_file "${CMAKE_CURRENT_BINARY_DIR}/${TARGET}_discovered_tests.cmake")
  set(include_file "${CMAKE_CURRENT_BINARY_DIR}/${TARGET}_discover_include.cmake")
  add_custom_command(TARGET ${TARGET} POST_BUILD
    BYPRODUCTS "${tests_file}"
    COMMAND "${CMAKE_COMMAND}"
            -D "TEST_EXECUTABLE=$<TARGET_FILE:${TARGET}>"
            -D "TEST_WORKING_DIR=${CMAKE_CURRENT_BINARY_DIR}"
            -D "CTEST_FILE=${tests_file}"
            -P "${PROJECT_SOURCE_DIR}/cmake/DiscoverDoctestScript.cmake"
    VERBATIM)
  file(WRITE "${include_file}"
    "if(EXISTS \"${tests_file}\")\n"
    "  include(\"${tests_file}\")\n"
    "else()\n"
    "  add_test(${TARGET}_NOT_BUILT ${TARGET}_NOT_BUILT)\n"
    "endif()\n")
  set_property(DIRECTORY APPEND PROPERTY TEST_INCLUDE_FILES "${include_file}")
endfunction()

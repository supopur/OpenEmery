# Run by oe_discover_doctest after the test executable is built (cmake -P).
# Inputs: TEST_EXECUTABLE, TEST_WORKING_DIR, CTEST_FILE, TEST_LABEL.

cmake_policy(SET CMP0057 NEW) # IN_LIST: cmake -P sets no policies of its own
if(NOT EXISTS "${TEST_EXECUTABLE}")
  message(FATAL_ERROR "Test executable '${TEST_EXECUTABLE}' does not exist")
endif()

execute_process(
  COMMAND "${TEST_EXECUTABLE}" --list-test-cases --no-skip
  OUTPUT_VARIABLE output
  RESULT_VARIABLE result
  WORKING_DIRECTORY "${TEST_WORKING_DIR}")
if(NOT result EQUAL 0)
  message(FATAL_ERROR "Listing the tests of '${TEST_EXECUTABLE}' failed (${result}):\n${output}")
endif()

# Test names may contain ';', '[' and ']', which CMake lists would split or mangle.
string(REPLACE "\r" "" output "${output}")
string(REPLACE ";" "<OE-SEMI>" output "${output}")
string(REPLACE "[" "<OE-LBRACKET>" output "${output}")
string(REPLACE "]" "<OE-RBRACKET>" output "${output}")
string(REPLACE "\n" ";" output "${output}")

set(script "")
set(seen "")
set(names "") # one per line, still escaped, for CheckTestNames.cmake
foreach(line IN LISTS output)
  if(line STREQUAL "" OR line MATCHES "^=+$" OR line MATCHES "^<OE-LBRACKET>doctest<OE-RBRACKET> ")
    continue()
  endif()
  string(APPEND names "${line}\n")
  string(REPLACE "<OE-SEMI>" ";" name "${line}")
  string(REPLACE "<OE-LBRACKET>" "[" name "${name}")
  string(REPLACE "<OE-RBRACKET>" "]" name "${name}")
  # doctest's --test-case filter has wildcards (* ?) that cannot be escaped, and splits at
  # commas (escaped below). A name with a wildcard would select other tests too.
  if(name MATCHES "[*?]")
    message(FATAL_ERROR "Test name '${name}' contains * or ?; doctest cannot filter for it exactly")
  endif()
  if(name IN_LIST seen)
    message(FATAL_ERROR "Two test cases are called '${name}'; names must be unique")
  endif()
  list(APPEND seen "${name}")
  string(REPLACE "," "\\," filter "${name}")
  # Bracket arguments (with a level no test name contains) pass the text through unchanged.
  # The regular expression marks a test that doctest skipped at registration (it needs game
  # data and OE_GAME_DIR is unset) as Skipped rather than Passed.
  string(APPEND script
    "add_test([==[${name}]==] [==[${TEST_EXECUTABLE}]==] [==[--test-case=${filter}]==] --case-sensitive=true)\n"
    "set_tests_properties([==[${name}]==] PROPERTIES WORKING_DIRECTORY [==[${TEST_WORKING_DIR}]==]"
    " SKIP_REGULAR_EXPRESSION \"test cases: 0 [|] 0 passed\""
    " LABELS [==[${TEST_LABEL}]==])\n")
endforeach()

if(script STREQUAL "")
  message(FATAL_ERROR "No test cases found in '${TEST_EXECUTABLE}'")
endif()
file(WRITE "${CTEST_FILE}" "${script}")
file(WRITE "${CTEST_FILE}.names" "${names}")

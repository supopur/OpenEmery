add_executable(oe_tests
  main.cpp
  core/test_bytes.cpp
  core/test_text.cpp
  vfs/test_path.cpp
  vfs/test_container.cpp
  vfs/test_vfs.cpp
  vfs/test_game_data.cpp
)
target_link_libraries(oe_tests PRIVATE oe::vfs doctest::doctest ZLIB::ZLIB)
oe_set_warnings(oe_tests)
add_test(NAME oe_tests COMMAND oe_tests)

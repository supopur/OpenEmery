add_executable(oe-game main.cpp menu.cpp settings.cpp multiplayer.cpp)
target_link_libraries(oe-game PRIVATE oe_gameplay)
oe_set_warnings(oe-game)

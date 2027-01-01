add_executable(oe-game main.cpp menu.cpp menu_logic.cpp background.cpp bug_page.cpp frontend.cpp modern_menu.cpp modern_lobby.cpp settings.cpp multiplayer.cpp internet.cpp studio_page.cpp)
target_link_libraries(oe-game PRIVATE oe_gameplay oe::soft_window)
add_dependencies(oe-game oe-bugsquasher)
oe_set_warnings(oe-game)

if(WIN32)
  # Explorer must not create a console for the game or its private pipe helper.
  set_target_properties(oe-game PROPERTIES WIN32_EXECUTABLE ON)
  if(MSVC)
    target_link_options(oe-game PRIVATE /ENTRY:mainCRTStartup)
  endif()
  set(online_link_options -ldflags=-H=windowsgui)
endif()

# Internet play is optional. No helper is needed for LAN or single player.
option(OE_BUILD_ONLINE "Build the internet helper alongside oe-game when Go is available" ON)
if(OE_BUILD_ONLINE AND OE_GO)
  add_custom_target(oe-game-online
    COMMAND "${CMAKE_COMMAND}" -E env CGO_ENABLED=0 "${OE_GO}" build -mod=readonly -trimpath
            ${online_link_options} -o "$<TARGET_FILE_DIR:oe-game>/oe-online${CMAKE_EXECUTABLE_SUFFIX}"
            ./cmd/oe-online
    WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}/online"
    VERBATIM)
  add_dependencies(oe-game oe-game-online)
endif()

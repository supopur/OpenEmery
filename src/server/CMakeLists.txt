# The game server (docs/multiplayer.md): the simulation, the scripts, the tick loop and the
# clients. No GPU or SDL: a dedicated server links only this.
find_package(Threads REQUIRED)
add_library(oe_server
  src/server.cpp
  src/session.cpp
  src/map_source.cpp
  src/order_log.cpp
  src/mod_config.cpp
  src/profile.cpp
  src/compat.cpp
)
add_library(oe::server ALIAS oe_server)
target_include_directories(oe_server PUBLIC include)
target_link_libraries(oe_server
  PUBLIC oe::core oe::net oe::sim oe::vfs
  PRIVATE oe::crash oe::roads oe::script oe::codec Threads::Threads)
oe_set_warnings(oe_server)

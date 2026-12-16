# The protocol between a game's server and its clients (docs/multiplayer.md): encoding,
# state deltas, the transport and the client. No GPU, SDL or scripts.
add_library(oe_net
  src/transport.cpp
  src/protocol.cpp
  src/replication.cpp
  src/client.cpp
)
add_library(oe::net ALIAS oe_net)
target_include_directories(oe_net PUBLIC include)
target_link_libraries(oe_net PUBLIC oe::core oe::sim)
oe_set_warnings(oe_net)

# The protocol between a game's server and its clients (docs/multiplayer.md): encoding,
# state deltas, the transport and the client. No GPU, SDL or scripts.
add_library(oe_net
  src/transport.cpp
  src/protocol.cpp
  src/replication.cpp
  src/client.cpp
  src/lobby.cpp
  src/replay.cpp
  src/replay_file.cpp
)
add_library(oe::net ALIAS oe_net)
target_include_directories(oe_net PUBLIC include)
target_link_libraries(oe_net PUBLIC oe::core oe::sim)
oe_set_warnings(oe_net)

find_package(Threads REQUIRED)
target_sources(oe_net PRIVATE src/lan.cpp src/lan_content.cpp src/lan_identity.cpp src/discovery.cpp)
target_include_directories(oe_net SYSTEM PRIVATE "${OE_MDNS_INCLUDE_DIR}")
# Homebrew Boost exposes all of /opt/homebrew/include, including unrelated OpenSSL
# headers. Prefer the selected TLS provider when linking the bundled LibreSSL.
target_link_libraries(oe_net PRIVATE ZLIB::ZLIB oe::vfs OpenSSL::SSL Boost::beast Threads::Threads)
if(WIN32)
  target_compile_definitions(oe_net PRIVATE _WIN32_WINNT=0x0A00 NOMINMAX WIN32_LEAN_AND_MEAN)
  target_link_libraries(oe_net PRIVATE ws2_32)
endif()

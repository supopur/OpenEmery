# Audio: mixer, voices, positional sound, streaming (D-020). No platform code:
# the audio device is in drivers.
find_package(Threads REQUIRED)
add_library(oe_audio
  src/spatial.cpp
  src/mixer.cpp
  src/engine.cpp
  src/library.cpp
  src/music.cpp
  src/ambience.cpp
  src/fire.cpp
  src/script_sounds.cpp
  src/thunder.cpp
  src/combat.cpp
)
add_library(oe::audio ALIAS oe_audio)
target_include_directories(oe_audio PUBLIC include)
target_link_libraries(oe_audio PUBLIC oe::core oe::model oe::vfs PRIVATE oe::codec Threads::Threads)
oe_set_warnings(oe_audio)

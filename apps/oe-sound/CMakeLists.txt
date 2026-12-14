# oe-sound: play, inspect and check sound files; measure the mixer (D-020).
# Plays through the audio device when the SDL3 drivers are built; otherwise it
# can still render to a WAV file.
add_executable(oe-sound main.cpp)
target_link_libraries(oe-sound PRIVATE oe::audio oe::codec oe::vfs)
if(TARGET oe_drivers)
  target_link_libraries(oe-sound PRIVATE oe::drivers)
  target_compile_definitions(oe-sound PRIVATE OE_SOUND_HAVE_DEVICE=1)
endif()
oe_set_warnings(oe-sound)

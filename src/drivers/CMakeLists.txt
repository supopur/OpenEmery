# Platform backends. The only module that includes SDL headers.
add_library(oe_drivers
  src/controls.cpp
  src/sdl_gpu_renderer.cpp
  src/online_process.cpp
  src/paths.cpp
  src/gpu_lights.cpp
  src/gpu_lamps.cpp
  src/gpu_bloom.cpp
  src/gpu_fog.cpp
  src/gpu_precip.cpp
  src/gpu_smaa.cpp
  src/gpu_ssr.cpp
)
add_library(oe::drivers ALIAS oe_drivers)
target_include_directories(oe_drivers PUBLIC include)
target_link_libraries(oe_drivers PUBLIC oe::core oe::model oe::render PRIVATE SDL3::SDL3 oe_imgui)
oe_set_warnings(oe_drivers)

# Audio output (SDL3 audio streams), D-020.
target_sources(oe_drivers PRIVATE src/sdl_audio_device.cpp)

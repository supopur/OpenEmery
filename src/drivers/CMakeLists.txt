# Platform backends. The only module that includes SDL headers.
add_library(oe_drivers
  src/controls.cpp
  src/sdl_gpu_renderer.cpp
  src/shaders.generated.cpp
  src/gpu_pipelines.cpp
  src/gpu_input.cpp
  src/gpu_uploads.cpp
  src/gpu_textures.cpp
  src/gpu_scene.cpp
  src/gpu_ground.cpp
  src/gpu_shadows.cpp
  src/gpu_particles.cpp
  src/online_process.cpp src/background_process.cpp src/map_picture.cpp
  src/paths.cpp
  src/gpu_lights.cpp
  src/gpu_lamps.cpp
  src/gpu_bloom.cpp
  src/gpu_lens.cpp
  src/gpu_fog.cpp
  src/gpu_precip.cpp
  src/gpu_smaa.cpp
  src/gpu_ssr.cpp
  src/gpu_sky.cpp
  src/gpu_upscale.cpp
  src/gpu_mods.cpp
  src/mod_shaders.cpp
  src/mod_session.cpp
)
add_library(oe::drivers ALIAS oe_drivers)
target_include_directories(oe_drivers PUBLIC include)
target_link_libraries(oe_drivers PUBLIC oe::core oe::model oe::render PRIVATE oe::crash oe::vfs SDL3::SDL3 oe_imgui)
oe_set_warnings(oe_drivers)

# Audio output (SDL3 audio streams), D-020.
target_sources(oe_drivers PRIVATE src/sdl_audio_device.cpp)

# Films (docs/studio-plan.md "Export"): the system's encoder, an installed ffmpeg, or PNG files.
target_sources(oe_drivers PRIVATE src/video_writer.cpp src/video_writer_ffmpeg.cpp)
target_link_libraries(oe_drivers PRIVATE oe::codec)
if(APPLE)
  target_sources(oe_drivers PRIVATE src/video_writer_mac.mm)
  set_source_files_properties(src/video_writer_mac.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
  set_target_properties(oe_drivers PROPERTIES OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED YES)
  target_link_libraries(oe_drivers PRIVATE "-framework AVFoundation" "-framework CoreMedia"
                        "-framework CoreVideo" "-framework Foundation")
elseif(WIN32)
  target_sources(oe_drivers PRIVATE src/video_writer_windows.cpp) # Media Foundation, loaded at run time
  target_link_libraries(oe_drivers PRIVATE ole32 mfuuid)
endif()

# Native triangle queries use a separate compute queue. The Vulkan loader is optional at runtime.
if(NOT OE_RAY_TRACING)
  target_sources(oe_drivers PRIVATE src/ray_none.cpp)
elseif(APPLE)
  target_sources(oe_drivers PRIVATE src/ray_metal.mm)
  set_source_files_properties(src/ray_metal.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
  set_target_properties(oe_drivers PROPERTIES OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED YES)
  target_link_libraries(oe_drivers PRIVATE "-framework Metal" "-framework Foundation")
else()
  target_sources(oe_drivers PRIVATE src/ray_vulkan.cpp)
  target_link_libraries(oe_drivers PRIVATE Vulkan::Headers)
endif()

# The window of oe-bugsquasher and oe-setup, drawn without a GPU.
add_library(oe_soft_window src/soft_window.cpp)
add_library(oe::soft_window ALIAS oe_soft_window)
target_include_directories(oe_soft_window PUBLIC include)
target_link_libraries(oe_soft_window PUBLIC oe::core oe::model PRIVATE SDL3::SDL3)
if(WIN32)
  target_link_libraries(oe_soft_window PRIVATE dwmapi)
endif()
oe_set_warnings(oe_soft_window)

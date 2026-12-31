# Rendering that does not depend on a GPU API: meshes laid out for drawing,
# animation and skinning, terrain geometry, cameras. GPU backends live in drivers.
add_library(oe_render
  src/math.cpp
  src/mesh.cpp
  src/mesh_lod.cpp
  src/model_prepare.cpp
  src/mesh_order.cpp
  src/mesh_simplify.cpp
  src/animation.cpp
  src/person_pose.cpp
  src/terrain.cpp
  src/terrain_lod.cpp
  src/ground_paint.cpp
  src/object_cards.cpp
  src/floor_tiles.cpp
  src/camera.cpp
  src/script_camera.cpp
  src/culling.cpp
  src/instances.cpp
  src/shadows.cpp
  src/texture_decode.cpp
  src/model_streaming.cpp
  src/range_allocator.cpp
  src/texture_streaming.cpp
  src/water.cpp
  src/water_ripples.cpp
  src/overlays.cpp
  src/fire.cpp
  src/combat.cpp
  src/dents.cpp
  src/removed_part.cpp
  src/roof_cut.cpp
  src/crash_debris.cpp
  src/loose_wheel.cpp
  src/ui.cpp
  src/soft_ui.cpp
  src/lights.cpp
  src/beacons.cpp
  src/emergency_shadows.cpp
  src/lamps.cpp
  src/hero_lights.cpp
  src/daylight.cpp
  src/look.cpp
  src/hose.cpp
  src/graphics_settings.cpp
  src/smaa.cpp
  src/smaa_tables.cpp
  src/ssr.cpp
  src/ray_ao.cpp
  src/ray_scene.cpp
  src/ray_lighting.cpp
  src/night_windows.cpp
  src/slush_map.cpp
  src/water_mask.cpp
  src/weather_textures.cpp
  src/sky.cpp
  src/precipitation.cpp
  src/snowflake_atlas.cpp
  src/storm.cpp
  src/target_highlight.cpp
  src/shot.cpp
)
add_library(oe::render ALIAS oe_render)
target_include_directories(oe_render PUBLIC include)
# oe::codec: graphics settings and ground materials use codec/native/toml.
find_package(Threads REQUIRED)
target_link_libraries(oe_render PUBLIC oe::core oe::model Threads::Threads PRIVATE oe::codec)
oe_set_warnings(oe_render)

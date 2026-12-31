# Codecs: file formats <-> model types.
# codec/legacy: Emergency 4 formats. Nothing outside this library may know them.
add_library(oe_codec
  src/legacy/xml.cpp
  src/legacy/controls.cpp
  src/legacy/e4m.cpp
  src/legacy/e4mod.cpp
  src/legacy/e4p.cpp
  src/legacy/v3o.cpp
  src/legacy/vmo.cpp
  src/legacy/smu.cpp
  src/legacy/tex.cpp
  src/legacy/vsf.cpp
  src/legacy/fonts.cpp
  src/legacy/terrain_types.cpp
  src/legacy/vehicle_sizes.cpp
  src/legacy/fire.cpp
  src/legacy/particle.cpp
  src/legacy/units.cpp
  src/legacy/collision.cpp
  src/legacy/lights.cpp
  src/legacy/prototype_source.cpp
  src/legacy/ui.cpp
  src/legacy/freeplay.cpp
  src/legacy/campaign.cpp
  src/legacy/soundtracks.cpp
)
add_library(oe::codec ALIAS oe_codec)
target_include_directories(oe_codec PUBLIC include)
target_link_libraries(oe_codec PUBLIC oe::core oe::model PRIVATE pugixml::pugixml ZLIB::ZLIB)
oe_set_warnings(oe_codec)

# codec/image: common image formats (DDS, PNG, JPEG, TGA, BMP), not specific to the original game.
target_sources(oe_codec PRIVATE
  src/image/bc1.cpp
  src/image/block.cpp
  src/image/dds.cpp
  src/image/exr.cpp
  src/image/image.cpp
  src/image/png.cpp
  src/image/truetype.cpp
)
# oe_bc: BC5 and BC7; oe_exr: OpenEXR (D-198).
target_link_libraries(oe_codec PRIVATE oe::stb oe_bc oe_exr)

# codec/audio: sound files (WAV, Ogg Vorbis through stb_vorbis), not specific to the original game.
target_sources(oe_codec PRIVATE
  src/audio/wav.cpp
  src/audio/vorbis.cpp
  src/audio/stb_vorbis_impl.cpp
)

# codec/native: the editor's native text files (TOML, D-097). legacy/asset_refs: what a legacy file
# refers to, for the editor's asset database.
target_sources(oe_codec PRIVATE
  src/native/toml.cpp
  src/native/table_binary.cpp
  src/native/markers.cpp
  src/native/lights.cpp
  src/native/prototype.cpp
  src/native/map.cpp
  src/native/roads.cpp
  src/native/scene.cpp
  src/native/rules.cpp
  src/native/baked.cpp
  src/native/floor_import.cpp
  src/native/mod_config.cpp
  src/native/mod_info.cpp
  src/native/compat.cpp
  src/native/look.cpp
  src/native/material.cpp
  src/legacy/asset_refs.cpp
)
# The compatibility rules of data/engine, built in (oe/codec/native/compat.hpp): a server mounts
# no engine data folder, and tests build rules without one.
set(OE_COMPAT_FILE ${PROJECT_SOURCE_DIR}/data/engine/OpenEmery/compat.toml)
file(READ ${OE_COMPAT_FILE} OE_COMPAT_TOML)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${OE_COMPAT_FILE})
configure_file(src/native/oe_builtin_compat.hpp.in generated/oe_builtin_compat.hpp @ONLY)
# The engine's own look (oe/codec/native/look.hpp), built in the same way.
set(OE_LOOK_FILE ${PROJECT_SOURCE_DIR}/data/engine/OpenEmery/look.toml)
file(READ ${OE_LOOK_FILE} OE_LOOK_TOML)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${OE_LOOK_FILE})
set(OE_SKY_FILE ${PROJECT_SOURCE_DIR}/data/engine/OpenEmery/sky.toml)
file(READ ${OE_SKY_FILE} OE_SKY_TOML)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${OE_SKY_FILE})
# The colour presets players choose from (render::LookPreset, the same names).
set(OE_LOOK_PRESETS "")
foreach(name photoreal cinematic film warm cold vivid)
  set(OE_PRESET_FILE ${PROJECT_SOURCE_DIR}/data/engine/OpenEmery/Looks/${name}.toml)
  file(READ ${OE_PRESET_FILE} OE_PRESET_TOML)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${OE_PRESET_FILE})
  string(APPEND OE_LOOK_PRESETS "    {\"${name}\", R\"oe_look(${OE_PRESET_TOML})oe_look\"},\n")
endforeach()
configure_file(src/native/oe_builtin_look.hpp.in generated/oe_builtin_look.hpp @ONLY)
target_include_directories(oe_codec PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)
find_package(Threads REQUIRED)
target_link_libraries(oe_codec PRIVATE $<BUILD_INTERFACE:tomlplusplus::tomlplusplus> Threads::Threads)

# codec/gltf: glTF 2.0 / GLB models <-> model::Mesh (cgltf wrapped, D-118), not legacy.
target_sources(oe_codec PRIVATE
  src/gltf/gltf.cpp
  src/gltf/import_settings.cpp
)
target_link_libraries(oe_codec PRIVATE oe::cgltf)

# codec/video: MPEG-1 clips (the supervisor window), not legacy. pl_mpeg and minimp3 are compiled in a
# library of their own, as C, without our warning flags (D-137).
add_library(oe_codec_video_impl STATIC
  src/video/pl_mpeg_impl.c
  src/video/minimp3_impl.c
)
target_link_libraries(oe_codec_video_impl PRIVATE oe::pl_mpeg oe::minimp3)
target_sources(oe_codec PRIVATE
  src/video/mpeg.cpp
  src/video/mpeg_player.cpp
)
target_link_libraries(oe_codec PRIVATE oe::pl_mpeg oe::minimp3 oe_codec_video_impl)

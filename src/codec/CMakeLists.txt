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
  src/image/dds.cpp
  src/image/image.cpp
  src/image/truetype.cpp
)
target_link_libraries(oe_codec PRIVATE oe::stb)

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
  src/native/markers.cpp
  src/native/lights.cpp
  src/native/prototype.cpp
  src/native/map.cpp
  src/native/baked.cpp
  src/native/floor_import.cpp
  src/native/mod_config.cpp
  src/legacy/asset_refs.cpp
)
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

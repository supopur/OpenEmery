# Codecs: file formats <-> model types.
# codec/legacy: Emergency 4 formats. Nothing outside this library may know them.
add_library(oe_codec
  src/legacy/xml.cpp
  src/legacy/e4m.cpp
  src/legacy/e4p.cpp
  src/legacy/v3o.cpp
  src/legacy/vmo.cpp
  src/legacy/smu.cpp
  src/legacy/tex.cpp
  src/legacy/vsf.cpp
  src/legacy/fonts.cpp
)
add_library(oe::codec ALIAS oe_codec)
target_include_directories(oe_codec PUBLIC include)
target_link_libraries(oe_codec PUBLIC oe::core oe::model PRIVATE pugixml::pugixml)
oe_set_warnings(oe_codec)

add_library(oe_vfs
  src/path.cpp
  src/container.cpp
  src/vfs.cpp
)
add_library(oe::vfs ALIAS oe_vfs)
target_include_directories(oe_vfs PUBLIC include)
target_link_libraries(oe_vfs PUBLIC oe::core PRIVATE ZLIB::ZLIB utf8proc)
oe_set_warnings(oe_vfs)

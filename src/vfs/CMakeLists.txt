add_library(oe_vfs
  src/path.cpp
  src/container.cpp
  src/vfs.cpp
  src/pack.cpp
)
add_library(oe::vfs ALIAS oe_vfs)
target_include_directories(oe_vfs PUBLIC include)
find_package(Threads REQUIRED)
target_link_libraries(oe_vfs PUBLIC oe::core PRIVATE ZLIB::ZLIB utf8proc Threads::Threads)
oe_set_warnings(oe_vfs)

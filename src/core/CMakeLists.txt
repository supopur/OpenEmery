add_library(oe_core
  src/archive_names.cpp
  src/text.cpp
)
add_library(oe::core ALIAS oe_core)
target_include_directories(oe_core PUBLIC include)
target_compile_features(oe_core PUBLIC cxx_std_20)
oe_set_warnings(oe_core)

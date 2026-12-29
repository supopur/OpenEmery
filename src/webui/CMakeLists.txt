# HTML interfaces of mods (docs/modding/html-ui.md): RmlUi lays a page out, QuickJS runs its
# script, and the result is a render::UiDrawList. No GPU, no platform code, no access to the game.
add_library(oe_webui
  src/html.cpp
  src/page_script.cpp
  src/page_host.cpp
)
add_library(oe::webui ALIAS oe_webui)
target_include_directories(oe_webui PUBLIC include)
target_link_libraries(oe_webui PUBLIC oe::core oe::model oe::render PRIVATE RmlUi::Core oe_quickjs)
oe_set_warnings(oe_webui)

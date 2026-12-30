# The in-game interface: dialogs from the UI model laid out, drawn into a
# render::UiDrawList and driven by pointer input. No GPU, no platform code.
add_library(oe_ui
  src/panel.cpp
  src/hud.cpp
  src/ticker.cpp
  src/event_names.cpp
  src/script_ui.cpp
  src/options_menu.cpp
  src/hud_callouts.cpp
  src/hud_purchase.cpp
  src/hud_page.cpp
  src/livery.cpp
  src/hud_minimap.cpp
  src/hud_messages_page.cpp
  src/hud_buy_page.cpp
  src/supervisor.cpp
  src/modern/kit.cpp
)
add_library(oe::ui ALIAS oe_ui)
target_include_directories(oe_ui PUBLIC include)
target_link_libraries(oe_ui PUBLIC oe::core oe::model oe::render)
oe_set_warnings(oe_ui)

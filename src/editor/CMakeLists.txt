# The editor's logic (docs/editor-plan.md): no SDL, no GPU, no ImGui, so it is unit-tested like
# every module. Documents, editor commands and the command stack go here (phase 0b); the user
# interface is in apps/oe-editor.
add_library(oe_editor
  src/preferences.cpp
)
add_library(oe::editor ALIAS oe_editor)
target_include_directories(oe_editor PUBLIC include)
target_link_libraries(oe_editor PUBLIC oe::core)
oe_set_warnings(oe_editor)

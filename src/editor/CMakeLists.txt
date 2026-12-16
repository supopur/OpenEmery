# The editor's logic (docs/editor-plan.md): no SDL, no GPU, no ImGui, so it is unit-tested like
# every module: documents, editor commands, the undo history, journal and recovery. The user
# interface is in apps/oe-editor.
add_library(oe_editor
  src/command_stack.cpp
  src/file_io.cpp
  src/journal.cpp
  src/open_document.cpp
  src/preferences.cpp
  src/selection.cpp
  src/test_document.cpp
)
add_library(oe::editor ALIAS oe_editor)
target_include_directories(oe_editor PUBLIC include)
target_link_libraries(oe_editor PUBLIC oe::core)
oe_set_warnings(oe_editor)

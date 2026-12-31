# The editor's logic (docs/editor-plan.md): no SDL, no GPU, no ImGui, so it is unit-tested like
# every module: documents, editor commands, the undo history, journal and recovery, the mod project
# and the asset database. The user interface is in apps/oe-editor.
add_library(oe_editor
  src/asset_index.cpp
  src/map_document.cpp
  src/material_document.cpp
  src/map_commands.cpp
  src/map_edit.cpp
  src/landscape.cpp
  src/ground_paint.cpp
  src/entity_edit.cpp
  src/map_properties.cpp
  src/map_picture.cpp
  src/map_files.cpp
  src/rename_asset.cpp
  src/transform.cpp
  src/gizmo.cpp
  src/modal.cpp
  src/view_axes.cpp
    src/viewport_controller.cpp
  src/prototype_document.cpp
  src/vehicle_edit.cpp
  src/new_prototype.cpp
  src/asset_folders.cpp
  src/light_edit.cpp
  src/light_shapes.cpp
  src/pick.cpp
  src/pick_list.cpp
  src/command_stack.cpp
  src/file_io.cpp
  src/journal.cpp
  src/open_document.cpp
  src/preferences.cpp
  src/project.cpp
  src/selection.cpp
  src/test_document.cpp
  src/thumbnail_cache.cpp
)
add_library(oe::editor ALIAS oe_editor)
target_include_directories(oe_editor PUBLIC include)
find_package(Threads REQUIRED)
target_link_libraries(oe_editor PUBLIC oe::core oe::model oe::roads oe::render oe::codec PRIVATE oe::vfs Threads::Threads)
oe_set_warnings(oe_editor)

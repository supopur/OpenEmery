# The editor (docs/editor.md). Its logic is in src/editor; this is the user interface.
add_executable(oe-editor main.cpp editor_app.cpp editor_viewport.cpp editor_reimport.cpp editor_map_files.cpp
  asset_browser.cpp new_prototype_dialog.cpp new_map_dialog.cpp settings_dialog.cpp thumbnails.cpp ball_preview.cpp picture_picker.cpp material_panel.cpp material_glue.cpp workspace.cpp map_view.cpp package_dialog.cpp bug_dialog.cpp ui_script.cpp
  map_tools.cpp landscape_tools.cpp road_tools.cpp road_draw.cpp road_panel.cpp road_advanced.cpp road_icons.cpp road_keys.cpp traffic_models.cpp transform_tools.cpp area_tool.cpp marker_panel.cpp properties_panel.cpp map_panels.cpp light_tools.cpp light_shape_mode.cpp light_panels.cpp light_sequencer.cpp vehicle_panels.cpp prototype_panels.cpp livery_picker.cpp widgets.cpp icons.cpp view_nav.cpp shell.cpp asset_rows.cpp)
target_link_libraries(oe-editor PRIVATE oe::bake oe::crash oe::editor oe::materials oe::script oe_view oe::drivers oe::ui oe_imgui lunasvg::lunasvg)
oe_set_warnings(oe-editor)
add_dependencies(oe-editor oe-bugsquasher)

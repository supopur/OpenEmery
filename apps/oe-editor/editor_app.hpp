#pragma once
// The editor's user interface: menu bar, dock space, panels, hotkeys and the 3D viewport.
//
// The open mod (Workspace: project, asset database, thumbnails), what the viewport shows (MapView:
// a model, or a map, its document and history, with MapTools to edit it) and the test document are
// held here: panels read them and change a document only through editor commands pushed on its
// history. Dropping an edited map asks first. The lights of a shown
// prototype are edited by LightTools, which has a document and history of its own.

#include "asset_browser.hpp"
#include "oe/codec/native/markers.hpp"
#include "oe/bake/project.hpp"

#include <future>
#include "keymap.hpp"
#include "light_tools.hpp"
#include "log.hpp"
#include "map_tools.hpp"
#include "map_view.hpp"
#include "material_panel.hpp"
#include "bug_dialog.hpp"
#include "new_map_dialog.hpp"
#include "package_dialog.hpp"
#include "settings_dialog.hpp"
#include "view_nav.hpp"
#include "workspace.hpp"

#include "oe/drivers/renderer.hpp"
#include "oe/model/image.hpp"
#include "oe/editor/map_picture.hpp"
#include "oe/editor/open_document.hpp"
#include "oe/editor/preferences.hpp"
#include "oe/editor/test_document.hpp"

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace oe::editor_app {

class EditorApp {
  public:
    // The references must outlive the editor.
    EditorApp(drivers::Renderer& renderer, editor::Preferences& preferences, Log& log, WorkspaceSetup setup);
    // Shows a model or prototype, or opens a map, from the open mod's files: now or, during a frame,
    // at the next one. "" shows nothing. An edited map is only dropped after asking.
    void show_model(const std::string& path) { show(path, false); }
    void open_map(const std::string& path) { show(path, true); }
    // Null without an open, loaded map.
    MapTools* tools() { return tools_.get(); }
    // Null unless the lights of the shown prototype are being edited.
    LightTools* lights() { return lights_.get(); }
    Environment& environment() { return environment_; }
    // For scripts and tests: what the map holds and whether it has been changed.
    std::size_t object_count() const;
    bool map_edited() const;
    // This frame's pinch of a touchpad (InputFrame::pinch), before frame().
    void pinch(float scale) { pinch_ *= scale; }
    // And how far its pointer moved (InputFrame::mouse_dx/dy), for flying with it captured.
    void motion(float dx, float dy) { motion_ = {motion_.x + dx, motion_.y + dy}; }
    // Whether a view change is still under way.
    bool view_gliding() const { return controls_.gliding(); }
    // Where the camera is, for scripts: yaw, pitch, distance and what it looks at.
    struct CameraState {
        float yaw, pitch, distance;
        Vec3 target;
    };
    std::optional<CameraState> camera_state() const;
    std::optional<Vec3> selected_position() const; // of the map's primary element, or the lights'
    // Selects the first element of the open map that the search finds and frames it.
    bool select_element(const std::string& words);
    // Whether the model or map asked for is all there.
    bool view_loaded() const { return !show_pending_ && (!view_ || view_->loaded() || view_->waiting()); }
    MapView* view() { return view_.get(); }
    const std::string& view_path() const { return view_path_; }
    // For ui_script.hpp: what is open and selected, and what "Browse..." chooses in place of the
    // system's dialog ("": the dialog).
    std::string project_folder() const;
    std::string selected_name() const;
    void script_folder_choice(std::string folder) { scripted_folder_ = std::move(folder); }
    // The maps of the open mod and the game, once the files are listed (empty before).
    std::vector<std::string> map_paths() const;
    bool assets_listed() const;

    // Opens a mod project or a legacy mod folder, now or, during a frame, at the next one; then the
    // map `map` if one is given. The error, or "".
    std::string open_mod(const std::filesystem::path& folder, std::string map = {});
    // Once, after the first open_mod() if there is one: browses the game alone otherwise.
    void start();
    // For a person at the window: before start(), opens the mod of the last run; restore_view()
    // then shows what was shown last, and remember_session() keeps the camera too.
    void restore_session();
    void restore_view();
    // Copies what is kept between runs into the preferences.
    void remember_session();
    // A test document: under the project if it is inside it.
    void open_test_document(const std::filesystem::path& file);
    AssetBrowser& assets() { return browser_; }
    // Brings the asset browser's tab to the front (in the next frames, once its window is there).
    void show_assets() { focus_assets_ = 2; }

    // Builds the frame's interface and draws the viewport's picture. Call between
    // Renderer::debug_ui_begin() and the call that presents it. Times are in seconds.
    void frame(double time, float dt);
    // Quit, or the window's close button: asks first if there are unsaved changes.
    void request_quit();
    bool quit_requested() const { return quit_; }
    BugDialog& bug_dialog() { return bug_dialog_; }
    // Files let go on the window: a zip, folder or pictures of a material are imported.
    void drop_files(std::vector<std::filesystem::path> files);
    // A fixed series of edits of the test document, for a picture or a check without a person.
    void make_test_edits();
    // Whether the last frame's picture was complete: the shadow cache fills a few tiles a frame, the
    // asset database is read in the background and thumbnails are made a few a frame.
    bool view_settled() const;
    std::string unsettled() const; // what view_settled() waits for

  private:
    // What is being edited: each has a layout of its own.
    enum class Context : std::uint8_t { Map, Prototype, Lights, Preview };
    enum class SidebarTab : std::uint8_t { Object, Map, History };
    Context context() const;
    std::string window_name(const char* title) const;
    void workspace_tabs();
    void properties_window();
    void enter_prototype(bool lights);
    void restore_camera();
    void run(Action action);
    void menu_item(Action action);
    void menu_bar();
    void dock_space();
    void viewport_panel(double time, float dt);
    void show(const std::string& path, bool map);
    void load_view();
    void reimport_model(const std::string& path); // at the start of a frame, once nothing is unsaved
    void reimport_pending();
    void poll_gltf_reimport(double time);
    void select(editor::ElementId id, bool toggle);
    void ask_before_map(std::function<void()> then);
    void map_popup();
    void edit_menu();
    void environment_popup();
    void palette_popup();
    void start_placing_selected_asset();
    void map_menu();
    void layer_menu();
    void map_outliner(editor::MapDocument& document);
    void map_inspector(editor::MapDocument& document);
    void object_fields(editor::MapDocument& document, editor::ElementId primary, bool several);
    // The fields of an area, line or point (editor/entity_edit.hpp), one table for every kind.
    void entity_fields(editor::MapDocument& document, editor::ElementId primary, bool several);
    void header_fields(editor::MapDocument& document, editor::ElementId primary, bool several);
    // The panel of the map's properties (properties_panel.cpp) and its map picture.
    void properties_content();
    struct MarkerState {
        codec::native::Markers list;
        std::vector<std::size_t> selected; // indices belong to this exact list, primary last
    };
    struct MarkerDraft : MarkerState {
        codec::native::Markers saved;
        std::optional<Bytes> base; // the marker file as read or written; none: there was none
        std::vector<MarkerState> undo, redo;
        std::optional<MarkerState> before;
        std::optional<editor::GizmoDrag> drag;
        std::optional<editor::ModalTransform> modal;
        editor::Handle hover = editor::Handle::None;
        bool expanded = false;
        bool active = false, placing = false, visible = true, reveal = false, pressed = false;
        std::optional<Vec2> box;
        char item[128]{};
        std::string error;
        void begin();
        void finish(bool keep = true);
        bool movable() const;
        Vec3 pivot() const;
        editor::Gizmo gizmo(const editor::PickView& view, const ToolSettings& settings) const;
        void transform(const editor::Motion& motion, Vec3 origin);
    };
    std::unordered_map<std::string, MarkerDraft> marker_drafts_;
    codec::native::Markers marker_clip_;
    std::function<void()> after_markers_;
    std::string marker_file_of_view() const;
    const MarkerDraft* current_markers() const;
    bool markers_dirty() const;
    MarkerDraft* marker_draft(bool existing_only = false);
    bool save_markers(MarkerDraft& draft);
    void marker_popup();
    void marker_outliner();
    void marker_inspector(MarkerDraft& d);
    void select_marker(MarkerDraft& d, std::size_t i, bool toggle);
    void create_marker(MarkerDraft& d, Vec3 position);
    bool marker_action(Action action);
    ToolSettings marker_settings() const;
    bool marker_viewport(Vec2 from, Vec2 size);
    void draw_markers(ImDrawList& draw, Vec2 from, Vec2 size);
    void picture_section(editor::MapDocument& document, editor::MapEdit& edit);
    void apply_text();             // what has been typed into an inspector field
    void control_camera(float dt); // of the viewport item just submitted
    void fly(float dt);
    editor::ViewportWorld viewport_world();
    // Runs what moves the camera in one step (framing), and glides there instead.
    void gliding(const std::function<void()>& move);
    void run_in_view(Action action); // run() for what the tools and the view have
    void view_action(Action action); // axis views, orbit steps and zoom
    bool road_tools_open() const;
    void asset_panel();
    // Materials (material_glue.cpp).
    struct SlotEdit {
        std::string file;  // in the mod
        std::string model; // whose slots it lists
        std::filesystem::path disk;
        std::optional<std::string> before, after; // the file's text; none: no file
    };
    MaterialPanel* materials(); // null without a workspace
    void materials_frame();
    void materials_written(std::vector<std::string> paths);
    void ask_before_materials(std::function<void()> then);
    void choose_material_source(bool folder);
    void take_material_choice();
    void set_slot(const MaterialTarget& target, const std::string& material);
    void apply_slots(const SlotEdit& edit, const std::optional<std::string>& text);
    bool slot_history(Action action); // undo and redo of a shown model's materials
    void material_drop(Vec2 from, Vec2 size);
    void draw_drop_target(ImDrawList& draw, Vec2 from, Vec2 size);
    void new_prototype(const NewPrefill& prefill);
    void new_prototype_popup();
    void edit_new_prototype(); // once the created one is shown
    void switch_workspace();
    // Runs `then` at once, or after asking what to do with unsaved changes that it would drop.
    void ask_before(std::function<void()> then);
    void mod_menu();
    void show_dialog(bool create);
    void show_new_map_dialog();
    void mod_dialog();
    void new_map_dialog();
    std::string create_mod();
    std::string create_map();
    void outliner_panel();
    void inspector_content();
    void history_content();
    void recovery_popup();
    void unsaved_popup();
    void update_title();
    // The test document, if it can be edited now; else null.
    editor::TestDocument* editable();
    void add_marker();
    void delete_selected();
    bool save();
    // The open map: whether it can be saved here ("" if it can), and saving it. An imported map
    // becomes a native one, Maps/<its name>/, in the open mod.
    std::string map_save_refusal() const;
    bool save_map();
    void map_save_popup();
    // "" if the open mod can take native maps.
    std::string map_write_refusal() const;
    // Where the native map `path` is on the disk (its folder); empty if nowhere.
    std::filesystem::path native_map_folder(const std::string& path) const;
    // How the map in `folder` of the open mod is opened to be saved.
    editor::OpenDocument::Options map_options(const std::filesystem::path& folder) const;
    // "Maps/<name>" for the imported map that is open.
    std::string imported_map_folder() const;
    // Renaming a file of the mod from the asset browser: the dialog, and then the rename itself,
    // between frames with nothing open.
    void rename_popup();
    void rename_pending();
    void log_panel();
    // Whether the shown thing is a prototype that lights can be edited of.
    bool can_edit_lights() const;
    void edit_lights();
    bool save_lights();
    void sequencer_panel();
    void lights_popups();
    // The document with unsaved changes of an earlier run, if one waits for an answer.
    editor::OpenDocument* pending_recovery();
    void about_popup();
    void frame_scene();

    drivers::Renderer& renderer_;
    editor::Preferences& preferences_;
    Log& log_;
    std::future<bake::Report> bake_job_;
    bake::Report bake_report_;
    std::filesystem::path bake_root_;
    bool show_problems_ = false;
    WorkspaceSetup setup_;
    std::unique_ptr<Workspace> workspace_;
    std::unique_ptr<MaterialPanel> materials_; // reads workspace_'s files: declared after it
    std::optional<MaterialTarget> drop_target_;
    std::filesystem::path dropped_; // a source to import
    bool picking_material_ = false;
    std::vector<SlotEdit> slot_undo_, slot_redo_;
    std::string slot_view_; // the model those are of
    std::unique_ptr<MapView> view_; // reads workspace_'s files: declared after it
    std::string view_path_;         // what to show, kept when the mod changes
    bool view_is_map_ = false;
    bool show_pending_ = false;

    // The outliner: its rows are made again when the search, the map or a group's state changes.
    struct OutlinerRow {
        editor::MapLayer layer;
        std::int32_t element = -1; // -1: the layer's header
    };
    std::array<char, 128> outliner_query_{};
    std::vector<OutlinerRow> outliner_rows_;
    std::vector<std::uint32_t> outliner_found_;
    std::array<bool, editor::kMapLayers> outliner_open_{};
    bool outliner_dirty_ = true;
    editor::ElementId outliner_shows_;   // the selection the list has scrolled to
    std::unique_ptr<MapTools> tools_;    // of view_'s map: declared after it
    std::unique_ptr<LightTools> lights_; // of view_'s prototype: declared after it
    editor::LightClip light_clip_;       // copied lights, kept between vehicles
    std::function<void()> after_lights_;
    bool ask_lights_ = false, ask_legacy_save_ = false, close_lights_ = false;
    bool files_stale_ = false; // a new file was written into the mod
    int focus_sequencer_ = 0;
    ToolSettings tool_settings_;
    ViewNav nav_;
    editor::ViewportController controls_;
    Vec2 picture_from_, picture_extent_; // the viewport's picture, in window pixels
    Environment environment_;
    std::function<void()> after_map_;
    bool ask_map_ = false;
    std::string recovery_error_;
    bool ask_new_map_ = false; // saving would make a folder in a legacy mod
    std::string rename_asset_; // the path of the asset being renamed; "" none
    std::array<char, 101> rename_edit_{};
    std::size_t rename_left_ = 0; // original-format files that name it and are not changed
    bool rename_now_ = false;
    // The quick search.
    bool palette_open_ = false;
    std::array<char, 128> palette_query_{};
    int palette_row_ = 0;
    // The inspector's fields while they are edited.
    std::uint64_t field_gesture_ = 0;
    std::uint64_t properties_gesture_ = 0;
    float boundary_inset_m_ = 20;
    model::Image picture_source_;      // the render or import being touched up; empty: none
    editor::PictureLook picture_look_;
    int picture_resolution_ = 2;
    float picture_aspect_ = 1;
    bool picture_refresh_ = false;
    std::uint64_t picture_image_ = 0;  // the interface's picture of what is shown
    std::optional<Bytes> picture_loaded_; // the document's picture the interface shows (none: show it again)
    std::array<char, 512> picture_path_{};
    std::string picture_message_;
    std::array<char, 128> text_edit_{};
    std::array<char, 512> entity_text_{}; // a text field of an area being typed into
    editor::ElementId text_target_;
    int text_field_ = 0; // 0: none is being typed into
    PackageDialog package_;
    std::size_t said_ = 0; // lines of the log shown over the picture so far, and since when
    double said_at_ = 0;
    std::string text_before_;                  // what the field held when typing began
    std::vector<editor::ElementId> text_ids_;  // the objects the typed text is for
    std::vector<std::string> command_names_;   // of the mounted command scripts; read when first needed
    std::vector<std::string> path_names_;      // of the map's paths
    std::uint64_t path_names_revision_ = ~std::uint64_t{0};
    std::array<float, 3> euler_edit_{};
    bool euler_active_ = false;
    float turn_edit_ = 0;
    std::unordered_map<std::string, std::vector<std::string>> prototype_commands_; // by folded path
    std::unordered_map<std::string, std::vector<MapView::OptionalPart>> optional_parts_;
    std::uint64_t outliner_revision_ = 0;
    std::unique_ptr<editor::Project> next_project_; // becomes the workspace's at the next frame
    bool switch_pending_ = false;
    AssetBrowser browser_;
    NewPrototypeDialog new_dialog_;
    std::string edit_new_; // a prototype just created, to be edited when it is shown
    // The test document: the project's, or its own if it is outside one.
    editor::OpenDocument* document_ = nullptr;
    std::unique_ptr<editor::OpenDocument> own_document_;
    std::function<void()> after_ask_;
    bool in_frame_ = false;
    int focus_assets_ = 0; // frames until the asset browser's tab is brought to the front
    SidebarTab sidebar_tab_ = SidebarTab::Object;
    editor::ElementId sidebar_selection_; // the one the panel last turned to
    bool edit_new_lights_ = false;        // edit_new_ is opened for its lights
    bool remember_ = false, camera_pending_ = false;
    double camera_kept_ = 0; // when the session was last copied into the preferences

    enum class Dialog : std::uint8_t { None, NewMod, OpenMod, NewMap };
    Dialog dialog_ = Dialog::None;
    std::array<char, 1024> folder_edit_{};
    std::array<char, 65> id_edit_{};
    std::array<char, 128> mod_name_edit_{}, author_edit_{};
    std::array<char, 32> version_edit_{};
    std::array<char, 512> info_edit_{};
    NewMapDialog new_map_;
    std::string dialog_error_;
    std::string scripted_folder_;
    std::string title_;
    std::array<char, 128> name_edit_{};
    editor::ElementId name_target_;
    bool name_active_ = false;
    bool ask_unsaved_ = false;
    std::size_t history_shown_ = 0; // the position the History panel last scrolled to
    std::string view_error_;        // the last one logged, so that it is logged once
    bool reset_layout_ = false;
    bool open_about_ = false;
    BugDialog bug_dialog_{renderer_, log_};
    SettingsDialog settings_;
    float applied_ui_scale_ = 1.0f;
    bool quit_ = false;
    editor::ScrollSource scroll_source_;
    float pinch_ = 1;
    Vec2 motion_;
    std::string reimport_; // the model to load again; "" none
    bool reimport_waits_ = false;
    double gltf_poll_time_ = 0;
    std::string gltf_watched_path_;
    std::filesystem::file_time_type gltf_watched_mtime_{};
    std::filesystem::file_time_type gltf_settings_mtime_{};
};

} // namespace oe::editor_app

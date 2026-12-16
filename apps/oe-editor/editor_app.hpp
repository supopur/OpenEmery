#pragma once
// The editor's user interface: menu bar, dock space, panels, hotkeys and the 3D viewport.
//
// The open mod (Workspace: project, asset database, thumbnails) and the open document are held
// here: panels read them and change a document only through editor commands pushed on its history.
// Until maps open (phase 0d) the only document is the test one; the viewport shows one model, which
// is not a document.

#include "asset_browser.hpp"
#include "keymap.hpp"
#include "log.hpp"
#include "scene.hpp"
#include "workspace.hpp"

#include "oe/drivers/renderer.hpp"
#include "oe/editor/open_document.hpp"
#include "oe/editor/preferences.hpp"
#include "oe/editor/test_document.hpp"

#include <array>
#include <functional>
#include <memory>
#include <string>

namespace oe::editor_app {

class EditorApp {
  public:
    // `model_path`: what `scene` shows, empty for nothing. The references must outlive the editor.
    EditorApp(drivers::Renderer& renderer, viewer::Scene& scene, editor::Preferences& preferences, Log& log,
              std::string model_path, WorkspaceSetup setup);

    // Opens a mod project or a legacy mod folder, now or, during a frame, at the next one.
    // The error, or "".
    std::string open_mod(const std::filesystem::path& folder);
    // Once, after the first open_mod() if there is one: browses the game alone otherwise.
    void start();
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
    // A fixed series of edits of the test document, for a picture or a check without a person.
    void make_test_edits();
    // Whether the last frame's picture was complete: the shadow cache fills a few tiles a frame, the
    // asset database is read in the background and thumbnails are made a few a frame.
    bool view_settled() const;

  private:
    void run(Action action);
    void menu_item(Action action);
    void menu_bar();
    void dock_space();
    void viewport_panel(double time, float dt);
    void control_camera(float dt); // of the viewport item just submitted
    void asset_panel();
    void switch_workspace();
    // Runs `then` at once, or after asking what to do with unsaved changes that it would drop.
    void ask_before(std::function<void()> then);
    void mod_menu();
    void show_dialog(bool create);
    void mod_dialog();
    std::string create_mod();
    void outliner_panel();
    void inspector_panel();
    void history_panel();
    void recovery_popup();
    void unsaved_popup();
    void update_title();
    // The test document, if it can be edited now; else null.
    editor::TestDocument* editable();
    void add_marker();
    void delete_selected();
    bool save();
    void log_panel();
    void about_popup();
    void frame_scene();

    drivers::Renderer& renderer_;
    viewer::Scene& scene_;
    editor::Preferences& preferences_;
    Log& log_;
    std::string model_path_;
    WorkspaceSetup setup_;
    std::unique_ptr<Workspace> workspace_;
    std::unique_ptr<editor::Project> next_project_; // becomes the workspace's at the next frame
    bool switch_pending_ = false;
    AssetBrowser browser_;
    // The test document: the project's, or its own if it is outside one.
    editor::OpenDocument* document_ = nullptr;
    std::unique_ptr<editor::OpenDocument> own_document_;
    std::function<void()> after_ask_;
    bool in_frame_ = false;
    int focus_assets_ = 0; // frames until the asset browser's tab is brought to the front

    enum class Dialog : std::uint8_t { None, NewMod, OpenMod };
    Dialog dialog_ = Dialog::None;
    std::array<char, 1024> folder_edit_{};
    std::array<char, 65> id_edit_{};
    std::array<char, 128> mod_name_edit_{}, author_edit_{};
    std::array<char, 32> version_edit_{};
    std::array<char, 512> info_edit_{};
    std::string dialog_error_;
    std::string title_;
    std::array<char, 128> name_edit_{};
    editor::ElementId name_target_;
    bool name_active_ = false;
    bool ask_unsaved_ = false;
    std::size_t history_shown_ = 0; // the position the History panel last scrolled to
    std::string view_error_;        // the last one logged, so that it is logged once
    bool reset_layout_ = false;
    bool open_about_ = false;
    bool quit_ = false;
};

} // namespace oe::editor_app

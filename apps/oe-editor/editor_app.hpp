#pragma once
// The editor's user interface: menu bar, dock space, panels, hotkeys and the 3D viewport.
//
// The open document (oe::editor) is owned here: panels read it and change it only through editor
// commands pushed on its history. Until maps open (phase 0d) the only document is the test one; the
// viewport shows one model, which is not a document.

#include "keymap.hpp"
#include "log.hpp"
#include "scene.hpp"

#include "oe/drivers/renderer.hpp"
#include "oe/editor/open_document.hpp"
#include "oe/editor/preferences.hpp"
#include "oe/editor/test_document.hpp"

#include <array>
#include <memory>
#include <string>

namespace oe::editor_app {

class EditorApp {
  public:
    // `model_path`: what `scene` shows, empty for nothing. `document`: a test document, or null.
    // The references must outlive the editor.
    EditorApp(drivers::Renderer& renderer, viewer::Scene& scene, editor::Preferences& preferences, Log& log,
              std::string model_path, std::unique_ptr<editor::OpenDocument> document);

    // Builds the frame's interface and draws the viewport's picture. Call between
    // Renderer::debug_ui_begin() and the call that presents it. Times are in seconds.
    void frame(double time, float dt);
    // Quit, or the window's close button: asks first if there are unsaved changes.
    void request_quit();
    bool quit_requested() const { return quit_; }
    // A fixed series of edits of the test document, for a picture or a check without a person.
    void make_test_edits();
    // Whether the viewport's picture of the last frame was complete: the shadow cache fills a few
    // tiles a frame, so the first frames show coarse shadows.
    bool view_settled() const;

  private:
    void run(Action action);
    void menu_item(Action action);
    void menu_bar();
    void dock_space();
    void viewport_panel(double time, float dt);
    void control_camera(float dt); // of the viewport item just submitted
    void placeholder_panel(const char* name, bool& open, const char* text);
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
    std::unique_ptr<editor::OpenDocument> document_;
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

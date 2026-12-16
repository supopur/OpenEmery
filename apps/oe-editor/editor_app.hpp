#pragma once
// The editor's user interface: menu bar, dock space, panels, hotkeys and the 3D viewport.
//
// Documents and the command stack (docs/editor-plan.md phase 0b, src/editor) will be owned here:
// panels read a document and change it only through editor commands. Today there is nothing to
// edit; the viewport shows one model.

#include "keymap.hpp"
#include "log.hpp"
#include "scene.hpp"

#include "oe/drivers/renderer.hpp"
#include "oe/editor/preferences.hpp"

#include <string>

namespace oe::editor_app {

class EditorApp {
  public:
    // `model_path`: what `scene` shows, empty for nothing. All must outlive the editor.
    EditorApp(drivers::Renderer& renderer, viewer::Scene& scene, editor::Preferences& preferences, Log& log,
              std::string model_path);

    // Builds the frame's interface and draws the viewport's picture. Call between
    // Renderer::debug_ui_begin() and the call that presents it. Times are in seconds.
    void frame(double time, float dt);
    bool quit_requested() const { return quit_; }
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
    void log_panel();
    void about_popup();
    void frame_scene();

    drivers::Renderer& renderer_;
    viewer::Scene& scene_;
    editor::Preferences& preferences_;
    Log& log_;
    std::string model_path_;
    std::string view_error_; // the last one logged, so that it is logged once
    bool reset_layout_ = false;
    bool open_about_ = false;
    bool quit_ = false;
};

} // namespace oe::editor_app

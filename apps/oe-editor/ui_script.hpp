#pragma once
// Clicks and typing from a file, for checking the interface without a person (--ui-script).
//
// Widgets a script can reach are named with ui_mark() right after they are submitted. One command
// per line; a command that is not true within a minute (or a widget that is not there) fails the script:
//
//   click <mark> [fx fy]   press and release at the widget (at that fraction of its size)
//   double-click <mark>
//   type <text>            into the focused field
//   key <enter|escape|backspace|select-all>
//   folder <path>          what the next "Browse..." chooses, in place of the system's dialog
//   wait <mark>            until the widget is there
//   gone <mark>            until it is not
//   project <text>         until the open mod's folder contains it ("none": no mod is open)
//   log <text>             until a line of the Log panel contains it
//   selected <text>        until the selected element's name contains it ("none": nothing)
//   loaded                 until the viewport's content is all there
//   remember               keeps the selected element's name
//   same, differs          until the selected element's name is (is not) the remembered one
//   frames <n>
//   settled                until the picture is complete (shadows, thumbnails)
//   screenshot <png>       saves the window as the next frame draws it
//
// Empty lines and lines starting with '#' are left out. The editor quits when the script ends.

#include "oe/core/result.hpp"

#include <chrono>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace oe::editor_app {

class EditorApp;
class Log;

// Names the widget just submitted. Does nothing unless a script runs.
void ui_mark(const std::string& name);

class UiScript {
  public:
    Result<void> load(const std::filesystem::path& file);
    // Before each frame's Renderer::debug_ui_begin(): gives it the input of that frame. False once
    // the script has ended or failed.
    bool step(EditorApp& app, const Log& log);
    bool failed() const { return failed_; }
    // The file asked for by "screenshot", once; else "".
    std::string take_screenshot() { return std::exchange(screenshot_, {}); }

  private:
    struct Command {
        int line = 0;
        std::string name, rest;
    };
    std::vector<Command> commands_;
    std::size_t at_ = 0;
    int phase_ = 0, waited_ = 0;
    std::chrono::steady_clock::time_point waiting_since_;
    bool failed_ = false;
    std::string remembered_;
    std::string screenshot_;
};

} // namespace oe::editor_app

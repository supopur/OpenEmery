#pragma once
// Clicks and typing from a file, for checking the interface without a person (--ui-script).
//
// Widgets a script can reach are named with ui_mark() right after they are submitted. One command
// per line; a command that is not true within a minute (or a widget that is not there) fails the script:
//
//   click <mark> [fx fy]   press and release at the widget (at that fraction of its size)
//   add-click <mark>       with Ctrl (Cmd) held; range-click: Shift; menu-click: right button
//   double-click <mark>
//   type <text>            into the focused field
//   key <name>             with ctrl+, shift+ and alt+: enter, escape, a..z, up, space, ...
//   drag <mark> <dx> <dy>  press at the widget, move by that many pixels, let go
//   folder <path>          what the next "Browse..." chooses, in place of the system's dialog
//   wait <mark>            until the widget is there
//   gone <mark>            until it is not
//   project <text>         until the open mod's folder contains it ("none": no mod is open)
//   log <text>             until a line of the Log panel contains it
//   selected <text>        until the selected element's name contains it ("none": nothing)
//   loaded                 until the viewport's content is all there
//   remember [any]         keeps the selected element's name, place and the number of objects
//   same, differs          until the selected element's name is (is not) the remembered one
//   surfaces <+n|-n|0>     change in the number of drawable map surfaces since "remember"
//   look <x> <y> <metres>  the view at that place of the map, so much of it across
//   hover <mark> [fx fy]   the pointer over the widget, nothing pressed
//   roads <n>              until the map has that many pieces of road (between two nodes)
//   objects <+n|-n|0>      until the map holds that many more objects than at "remember"
//   moved, unmoved         until the selected element is elsewhere than (where) it was
//   edited <yes|no>        until the open map is changed (is as opened)
//   frames <n>
//   settled                until the picture is complete (shadows, thumbnails)
//   screenshot <png>       saves the window as the next frame draws it
//
// Empty lines and lines starting with '#' are left out. The editor quits when the script ends.

#include "oe/core/math.hpp"
#include "oe/core/result.hpp"

#include <array>
#include <chrono>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace oe::editor_app {

class EditorApp;
class Log;

// Names the widget just submitted. Does nothing unless a script runs.
void ui_mark(const std::string& name);
// Names a point of the window (a handle drawn in the viewport).
void ui_mark_at(const std::string& name, float x, float y);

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
    std::size_t remembered_count_ = 0, remembered_surfaces_ = 0;
    std::optional<Vec3> remembered_at_;
    std::optional<std::array<float, 6>> camera_; // yaw, pitch, distance, target
    std::pair<float, float> drag_from_{};
    std::string screenshot_;
};

} // namespace oe::editor_app

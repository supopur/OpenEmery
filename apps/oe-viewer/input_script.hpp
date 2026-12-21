#pragma once
// Timed input for a windowed run (--input <file>): the viewer plays it as if the
// mouse and keyboard did it, through the same InputFrame the window fills. For
// checking orders and the interface in a real window without a person at the
// controls, and for screenshots along the way.
//
// One step per line, `#` starts a comment:
//   <seconds> move <x> <y>       pointer to x, y (fractions of the window, 0..1)
//   <seconds> left <x> <y> [ctrl|shift]   left click there (press, then release next frame)
//   <seconds> down <x> <y> [ctrl|shift]   hold left through moves until "up"
//   <seconds> right <x> <y> [lctrl|rctrl]  right click with optional Ctrl key
//   <seconds> double <x> <y>     left double click there
//   <seconds> escape             the Escape key
//   <seconds> look <unit> [d]    centre the camera on a vehicle or person by name (d: its distance;
//                                `last`: the unit bought last)
//   <seconds> select <unit>      select a vehicle or person by name
//   <seconds> key <k>            press a key (one letter or digit, or F1..F3 or F10: N ignites, F1 blue lights, F10 options)
//   <seconds> command <name>     press this button of the selection's command bar (e.g. Extinguish)
//   <seconds> callout <id>       start this call of the mod's call list (as the debug HUD's Callouts panel)
//   <seconds> shot <file.png>    write a screenshot
//   <seconds> quit
// Seconds count from when the map has loaded.

#include "oe/drivers/renderer.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace oe::viewer {

class InputScript {
  public:
    // Reads a script; false with a message in `error` if a line is wrong.
    bool load(const std::string& path, std::string& error);
    bool empty() const { return steps_.empty(); }

    // Steps the input cannot do itself, for the viewer.
    struct Action {
        enum class Kind { Look, Select, Command, Callout, Shot, Quit } kind;
        std::string arg;
    };
    // Changes `in` for the steps due at `t` (seconds) in a window of `width` x
    // `height` drawable pixels; returns the other steps that became due.
    std::vector<Action> apply(drivers::InputFrame& in, double t, float width, float height);

  private:
    struct Step {
        double t = 0;
        std::string verb, arg;
        float x = 0, y = 0;
    };
    std::vector<Step> steps_;
    std::size_t next_ = 0;
    bool dragging_ = false;
    float x_ = -1, y_ = -1;             // pointer, drawable pixels
    drivers::Key click_modifier_ = drivers::Key::Count;
    enum class Release { None, Left, Right, Double } release_ = Release::None;
};

} // namespace oe::viewer

#pragma once
// Help > Report a bug (docs/crash-reports.md "Bug reports"): the user's words, a picture of the editor and
// everything else that is sent, to read first.

#include "oe/model/image.hpp"

#include <array>
#include <cstdint>
#include <string>

namespace oe::drivers {
class Renderer;
}

namespace oe::editor_app {

class Log;

class BugDialog {
  public:
    BugDialog(drivers::Renderer& renderer, Log& log) : renderer_(renderer), log_(log) {}
    ~BugDialog();
    BugDialog(const BugDialog&) = delete;
    BugDialog& operator=(const BugDialog&) = delete;

    void ask() { wait_ = 3; } // opens once the menu is gone and a picture was taken
    // After each frame. True: hand this frame's picture to open().
    bool wants_picture() { return wait_ > 0 && --wait_ == 0; }
    void open(model::Image picture);
    void draw(); // each frame

  private:
    void drop_picture();

    drivers::Renderer& renderer_;
    Log& log_;
    std::array<char, 2001> note_{}; // stays until it was sent
    std::string details_, error_;
    model::Image picture_;
    std::uint64_t image_ = 0; // picture_, for the interface
    int wait_ = 0;
    bool open_ = false, attach_ = true, sending_ = false;
};

} // namespace oe::editor_app

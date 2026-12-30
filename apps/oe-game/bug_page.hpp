#pragma once
// The page on which a player reports a bug (docs/crash-reports.md "Bug reports"): in the Esc menu with a picture
// of the game, in the main menu without.

#include "oe/model/image.hpp"

#include <string>
#include <vector>

namespace oe::game {

class Frontend;

class BugPage {
  public:
    // A text that was not sent yet stays; so does its picture, unless there is a new one.
    void open(Frontend& frontend, model::Image picture);
    // Inside a frame of the frontend. True: back.
    bool draw(Frontend& frontend);

  private:
    std::string note_, details_;
    std::vector<std::string> lines_; // of the details
    model::Image picture_;
    bool with_picture_ = true, waiting_ = false, sent_ = false;
};

} // namespace oe::game

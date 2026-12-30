#pragma once
// What the window shows, after the installer's design (docs/crash-reports.md "The window").

#include "soft_app/soft_app.hpp"

#include "oe/crash/report.hpp"
#include "oe/crash/send.hpp"
#include "oe/ui/modern/kit.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace oe::bugsquasher {

using soft_app::Assets;

enum class Action : std::uint8_t { None, Close, Restart, Copy, Folder, Send };

class Page {
  public:
    Page(crash::Report& report, Assets& assets);
    // Between the kit's begin and end.
    Action draw(ui::modern::Kit& kit);
    void show_report(bool on);
    void copied(double now) { copied_until_ = now + 2; }
    void failed(std::string message) { message_ = std::move(message); }
    void sending() { sending_ = true, message_.clear(); }
    void answered(crash::Answer answer);

  private:
    Action summary(ui::modern::Kit& kit);
    Action details(ui::modern::Kit& kit);

    crash::Report& report_;
    Assets& assets_;
    std::string_view line_; // under the title, one per window
    bool details_ = false;
    std::vector<std::string> lines_; // of the report, while it is shown
    double copied_until_ = 0;
    std::string message_;
    bool sending_ = false, sent_ = false;
    soft_app::Tape tape_;
};

} // namespace oe::bugsquasher

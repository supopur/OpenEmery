#pragma once
// The messages panel of the new interface (data/engine/OpenEmery/UI/Hud/messages.html): tasks, then calls,
// and the running message line, from the same HudData the original's top panel shows (ui::Hud). Like
// ui::HudPage it knows no HTML engine: it adds rows to the page's and takes the page's clicks.

#include "oe/model/ui.hpp"
#include "oe/model/ui_document.hpp"
#include "oe/ui/hud.hpp"
#include "oe/ui/page_rows.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <span>
#include <string>
#include <vector>

namespace oe::ui {

class HudMessagesPage {
  public:
    // The row of table "" with the panel's values.
    static constexpr std::int32_t kValuesRow = 10;
    // How long a message stays in the line at Ticker::kSpeed: this much, and more for each byte of it.
    static constexpr double kLineSeconds = 5, kLineSecondsPerByte = 0.06;

    // `strings`: titles may be ids of it.
    explicit HudMessagesPage(const model::StringTable& strings) : strings_(strings) {}

    // Adds its rows, between PageRows::begin and finish. Call it once a frame: it takes HudData::ticker,
    // and the first task opens the panel.
    void rows(PageRows& into, const HudData& data);
    // An action of the page; true if it was one of this panel's (their names start with "msg").
    bool act(const std::string& name, std::span<const model::UiField> arguments, const HudData& data,
             HudEvents& out);
    // The Tab key: opens the panel on the tasks, or closes it if it shows them. The caller checks
    // HudData::objectives_locked and keep_open, as for the original's panel.
    void toggle();
    // Opens the panel on a tab: 0 tasks and calls, 1 tips.
    void open_tab(int which);
    bool open() const { return open_; }
    int tab() const { return tab_; }

  private:
    struct Task {
        std::string label, points;
    };
    struct Call {
        std::uint32_t id = 0;
        std::string age;
    };
    struct Line {
        std::string time, text;
    };

    void take_tasks(const HudData& data);
    void run_line(const HudData& data);

    const model::StringTable& strings_;
    bool open_ = false, tasks_seen_ = false;
    int tab_ = 0;
    std::vector<TaskRow> tasks_; // what task_texts_ was made of
    std::vector<Task> task_texts_;
    std::vector<Call> calls_;   // the calls' ages as last written
    std::int64_t second_ = -1;  // of HudData::real_time, when all ages were written
    std::deque<Line> lines_;    // the first one is shown
    double line_until_ = -1;    // negative: the first one has not been shown yet
};

} // namespace oe::ui

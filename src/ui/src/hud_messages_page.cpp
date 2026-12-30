// The messages panel of the new interface (data/engine/OpenEmery/UI/Hud/messages.html). Which rows it has,
// their order and when it opens are the original panel's (hud_callouts.cpp, Hud::show_tasks).

#include "oe/ui/hud_messages_page.hpp"

#include <algorithm>
#include <cmath>
#include <string_view>

namespace oe::ui {

void HudMessagesPage::take_tasks(const HudData& data) {
    if (data.tasks == tasks_) {
        return;
    }
    // The first task opens the panel on it; later ones do not. A mission's objectives (no time) do not.
    if (!tasks_seen_ && !data.tasks.empty() && data.tasks.front().started >= 0) {
        tasks_seen_ = true;
        open_tab(0);
    }
    tasks_ = data.tasks;
    task_texts_.clear();
    for (const TaskRow& t : tasks_) {
        Task x;
        if (t.started >= 0) {
            x.label = page_clock(t.started) + " ";
            if (t.status != TaskStatus::Open) {
                x.points = std::to_string(t.points);
            }
        }
        x.label += strings_.text(t.title);
        task_texts_.push_back(std::move(x));
    }
}

void HudMessagesPage::run_line(const HudData& data) {
    for (const std::string& text : data.ticker) {
        if (!text.empty() && lines_.size() < Ticker::kMostItems) {
            lines_.push_back({page_clock(data.time_of_day_seconds), strings_.text(text)});
        }
    }
    if (!lines_.empty() && line_until_ >= 0 && data.real_time >= line_until_) {
        lines_.pop_front();
        line_until_ = -1;
    }
    if (!lines_.empty() && line_until_ < 0) {
        // Scripts set how fast the original's line runs; here a faster one stays shorter.
        const float slower = data.ticker_speed > 0 ? Ticker::kSpeed / data.ticker_speed : 1.0f;
        const double speed = static_cast<double>(slower);
        const double length = static_cast<double>(lines_.front().text.size());
        line_until_ = data.real_time + (kLineSeconds + kLineSecondsPerByte * length) * speed;
    }
}

void HudMessagesPage::rows(PageRows& into, const HudData& data) {
    take_tasks(data);
    run_line(data);

    const auto word = [this](const char* id, std::string_view fallback) {
        const std::string* t = strings_.find(id);
        return t ? std::string_view(*t) : fallback;
    };
    into.add("", kValuesRow)
        .flag("msg_open", open_)
        .number("msg_tab", tab_)
        .flag("msg_locked", data.objectives_locked)
        .flag("msg_kept", data.keep_open)
        .flag("msg_blink", data.objectives_blink)
        .flag("msg_empty", data.tasks.empty() && data.callouts.empty())
        .flag("msg_has_line", !lines_.empty())
        .text("msg_time", lines_.empty() ? std::string_view() : std::string_view(lines_.front().time))
        .text("msg_line", lines_.empty() ? std::string_view() : std::string_view(lines_.front().text))
        .text("msg_tasks_label", word("ID_STATIC_OBJECTIVES", "Tasks"))
        .text("msg_tips_label", word("ID_STATIC_TIPS", "Tips"));

    for (std::size_t i = 0; i < tasks_.size(); ++i) {
        const TaskStatus s = tasks_[i].status;
        into.add("msg_tasks", static_cast<std::int32_t>(i))
            .text("label", task_texts_[i].label)
            .text("points", task_texts_[i].points)
            .text("status", s == TaskStatus::Open       ? word("ID_RUNNING", "STILL OPEN")
                            : s == TaskStatus::Complete ? word("ID_SOLVED", "COMPLETE")
                                                        : word("ID_FAILED", "FAILED"))
            .text("state", s == TaskStatus::Open ? "open" : s == TaskStatus::Complete ? "done" : "failed");
    }

    // Ages are written once a second, all together: calls reported at different moments would else change
    // the table in nearly every frame.
    const auto second = static_cast<std::int64_t>(std::floor(data.real_time));
    const bool tick = second != second_;
    second_ = second;
    calls_.resize(data.callouts.size());
    for (std::size_t i = 0; i < data.callouts.size(); ++i) {
        const CalloutRow& c = data.callouts[i];
        Call& shown = calls_[i];
        if (tick || shown.id != c.id || shown.age.empty()) {
            shown.id = c.id;
            shown.age = page_time_left(c.age);
        }
        into.add("msg_calls", static_cast<std::int32_t>(c.id))
            .text("title", strings_.text(c.title))
            .text("age", shown.age)
            .number("casualties", c.casualties)
            .number("fires", c.fires)
            .text("colour", c.colour == CalloutColour::Grey     ? "grey"
                            : c.colour == CalloutColour::Orange ? "orange"
                                                                : "red");
    }
}

bool HudMessagesPage::act(const std::string& name, std::span<const model::UiField> arguments,
                          const HudData& data, HudEvents& out) {
    if (name == "msg_toggle") {
        // The original's open and close buttons: locked by a script, or only the closing one.
        if (!data.objectives_locked && !(open_ && data.keep_open)) {
            open_ = !open_;
        }
        return true;
    }
    if (name != "msg_tab" && name != "msg_task" && name != "msg_call") {
        return false;
    }
    if (arguments.empty()) {
        return true;
    }
    // A page's whole number may arrive as either kind.
    const model::UiField& a = arguments.front();
    const int i = a.type == model::UiValueType::Float ? static_cast<int>(a.number) : a.integer;
    if (name == "msg_tab") {
        if (i == 0 || i == 1) {
            open_tab(i);
        }
    } else if (name == "msg_task") {
        if (i >= 0 && static_cast<std::size_t>(i) < data.tasks.size()) {
            out.show_task = i;
        }
    } else {
        const auto id = static_cast<std::uint32_t>(i);
        const auto here = [id](const CalloutRow& c) { return c.id == id; };
        if (std::any_of(data.callouts.begin(), data.callouts.end(), here)) {
            out.show_callout = id;
        }
    }
    return true;
}

void HudMessagesPage::toggle() {
    if (open_ && tab_ == 0) {
        open_ = false;
    } else {
        open_tab(0);
    }
}

void HudMessagesPage::open_tab(int which) {
    tab_ = std::clamp(which, 0, 1);
    open_ = true;
}

} // namespace oe::ui

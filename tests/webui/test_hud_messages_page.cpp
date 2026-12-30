// The new interface's messages panel without a page: HudData in as rows, the page's actions out as HudEvents.

#include "oe/ui/hud_messages_page.hpp"

#include <doctest/doctest.h>

#include <string>
#include <vector>

using namespace oe;

namespace {

struct Panel {
    model::StringTable strings;
    ui::HudMessagesPage page{strings};
    ui::PageRows store;
    ui::HudData data;
    ui::HudEvents events;
    std::vector<model::UiRow> made;

    void frame() {
        store.begin();
        page.rows(store, data);
        made = store.finish();
        data.ticker.clear();
    }
    std::size_t count(const std::string& table) const {
        std::size_t n = 0;
        for (const model::UiRow& r : made) {
            n += r.table == table ? 1u : 0u;
        }
        return n;
    }
    // The field of the `at`th row of a table; an empty one if there is none.
    model::UiField field(const std::string& table, std::size_t at, const std::string& name) const {
        for (const model::UiRow& r : made) {
            if (r.table != table || at-- != 0) {
                continue;
            }
            for (const model::UiField& f : r.fields) {
                if (f.name == name) {
                    return f;
                }
            }
            break;
        }
        return {};
    }
    std::string text(const std::string& table, std::size_t at, const std::string& name) const {
        return field(table, at, name).text;
    }
    bool flag(const std::string& name) const { return field("", 0, name).integer != 0; }
    bool act(const std::string& name, int i = -1) {
        events = {};
        std::vector<model::UiField> arguments;
        if (i >= 0) {
            model::UiField f;
            f.name = "i";
            f.type = model::UiValueType::Int;
            f.integer = i;
            arguments.push_back(f);
        }
        return page.act(name, arguments, data, events);
    }
};

ui::TaskRow task(double started, const std::string& title, ui::TaskStatus status = ui::TaskStatus::Open) {
    ui::TaskRow t;
    t.started = started;
    t.title = title;
    t.points = 25;
    t.status = status;
    return t;
}

} // namespace

TEST_CASE("hud messages page: closed and empty at the start") {
    Panel p;
    p.frame();
    CHECK_FALSE(p.page.open());
    CHECK_FALSE(p.flag("msg_open"));
    CHECK_FALSE(p.flag("msg_has_line"));
    CHECK(p.flag("msg_empty"));
    CHECK(p.count("msg_tasks") == 0);
    CHECK(p.count("msg_calls") == 0);
}

TEST_CASE("hud messages page: tasks show their time, state and points, then the calls") {
    Panel p;
    p.strings.entries["ID_FIRE"] = "Vehicle on fire!";
    p.data.tasks = {task(7 * 3600 + 31 * 60, "ID_FIRE"),
                    task(8 * 3600, "Flood", ui::TaskStatus::Complete),
                    task(-1, "Objective", ui::TaskStatus::Failed)};
    p.data.callouts = {{12, "Crash", 65, 2, 0, ui::CalloutColour::Red},
                       {4, "Cat", 3, 0, 1, ui::CalloutColour::Grey}};
    p.frame();
    CHECK(p.text("msg_tasks", 0, "label") == "07:31 Vehicle on fire!");
    CHECK(p.text("msg_tasks", 0, "status") == "STILL OPEN");
    CHECK(p.text("msg_tasks", 0, "points").empty());
    CHECK(p.text("msg_tasks", 1, "points") == "25");
    CHECK(p.text("msg_tasks", 1, "state") == "done");
    CHECK(p.text("msg_tasks", 2, "label") == "Objective");
    CHECK(p.text("msg_tasks", 2, "points").empty());
    CHECK(p.text("msg_calls", 0, "title") == "Crash");
    CHECK(p.text("msg_calls", 0, "age") == "1:05");
    CHECK(p.text("msg_calls", 0, "colour") == "red");
    CHECK(p.field("msg_calls", 0, "casualties").integer == 2);
    CHECK(p.text("msg_calls", 1, "colour") == "grey");
}

TEST_CASE("hud messages page: the first task opens the panel once") {
    Panel p;
    p.data.tasks = {task(100, "a")};
    p.frame();
    CHECK(p.page.open());
    p.page.toggle();
    CHECK_FALSE(p.page.open());
    p.data.tasks.push_back(task(200, "b"));
    p.frame();
    CHECK_FALSE(p.page.open());
}

TEST_CASE("hud messages page: a mission's objective does not open the panel") {
    Panel p;
    p.data.tasks = {task(-1, "a")};
    p.frame();
    CHECK_FALSE(p.page.open());
}

TEST_CASE("hud messages page: buttons obey the script's locks") {
    Panel p;
    CHECK(p.act("msg_toggle"));
    CHECK(p.page.open());
    p.data.keep_open = true;
    p.act("msg_toggle");
    CHECK(p.page.open());
    p.data.keep_open = false;
    p.act("msg_toggle");
    CHECK_FALSE(p.page.open());
    p.data.objectives_locked = true;
    p.act("msg_toggle");
    CHECK_FALSE(p.page.open());
    p.data.objectives_locked = false;
    p.act("msg_tab", 1);
    CHECK(p.page.open());
    CHECK(p.page.tab() == 1);
    p.page.toggle(); // from the tips to the tasks
    CHECK(p.page.open());
    CHECK(p.page.tab() == 0);
    CHECK_FALSE(p.act("speed", 1));
}

TEST_CASE("hud messages page: a row's click asks to look at it") {
    Panel p;
    p.data.tasks = {task(100, "a")};
    p.data.callouts = {{7, "Crash", 0, 0, 0, ui::CalloutColour::Orange}};
    p.act("msg_task", 0);
    CHECK(p.events.show_task == 0);
    p.act("msg_task", 1);
    CHECK_FALSE(p.events.show_task.has_value());
    p.act("msg_call", 7);
    CHECK(p.events.show_callout == 7u);
    p.act("msg_call", 8);
    CHECK_FALSE(p.events.show_callout.has_value());
}

TEST_CASE("hud messages page: ages change once a second, all together") {
    Panel p;
    p.data.real_time = 10;
    p.data.callouts = {{1, "a", 5.9, 0, 0, ui::CalloutColour::Orange}};
    p.frame();
    const std::vector<model::UiRow> before = p.made;
    p.data.real_time = 10.5;
    p.data.callouts[0].age = 6.4;
    p.frame();
    CHECK(p.made == before);
    p.data.real_time = 11;
    p.data.callouts[0].age = 6.9;
    p.frame();
    CHECK(p.text("msg_calls", 0, "age") == "0:06");
}

TEST_CASE("hud messages page: messages take turns in the line") {
    Panel p;
    p.data.real_time = 1;
    p.data.time_of_day_seconds = 7 * 3600;
    p.data.ticker = {"one", "two"};
    p.frame();
    CHECK(p.flag("msg_has_line"));
    CHECK(p.text("", 0, "msg_line") == "one");
    CHECK(p.text("", 0, "msg_time") == "07:00");
    p.data.real_time = 7;
    p.frame();
    CHECK(p.text("", 0, "msg_line") == "two");
    p.data.real_time = 13;
    p.frame();
    CHECK_FALSE(p.flag("msg_has_line"));
}

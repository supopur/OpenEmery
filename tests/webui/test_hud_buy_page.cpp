// The buy menu of the new interface (ui::HudBuyPage) alone: HudData in, rows out, actions in, HudEvents out.

#include "oe/ui/hud_buy_page.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

using namespace oe;

namespace {

model::UnitCatalog catalog() {
    model::UnitCatalog c;
    model::UnitEntry engine;
    engine.id = "RW";
    engine.prototype = "mod:Prototypes/rw.e4p";
    engine.price = 1500;
    engine.space = 2;
    engine.crew = {{"FF", 1}};
    engine.optional_crew = {"DIVER"};
    engine.equipment = {"HOSE"};
    c.units.push_back(engine);
    model::UnitEntry ladder;
    ladder.id = "DLK";
    ladder.prototype = "mod:Prototypes/dlk.e4p";
    ladder.price = 4000;
    ladder.count = 3;
    c.units.push_back(ladder);
    model::UnitEntry hidden = ladder;
    hidden.id = "FMB";
    hidden.hidden = true;
    c.units.push_back(hidden);
    model::UnitEntry ff;
    ff.id = "FF";
    ff.vehicle = false;
    ff.prototype = "mod:Prototypes/ff.e4p";
    ff.price = 25;
    c.units.push_back(ff);
    model::UnitEntry diver;
    diver.id = "DIVER";
    diver.vehicle = false;
    diver.price = 40;
    c.units.push_back(diver);
    model::EquipmentEntry hose;
    hose.id = "HOSE";
    hose.icon_images = {"mod:hose.dds", "", ""};
    c.equipment.push_back(hose);
    return c;
}

std::shared_ptr<const ui::HudFleet> fleet(int owned, int deployed, int free_spaces) {
    auto f = std::make_shared<ui::HudFleet>();
    f->active = true;
    f->parking = 35;
    f->free_spaces = free_spaces;
    f->units.push_back({"RW", owned, deployed, 15000, 7500});
    return f;
}

struct Menu {
    model::StringTable strings;
    model::UnitCatalog units = catalog();
    ui::HudBuyPage page{strings, units, [](const std::string& prototype, bool) {
                            return std::string_view(prototype.ends_with("rw.e4p") ? "unit:rw.png" : "");
                        }};
    ui::HudData data;
    ui::HudEvents events;
    ui::PageRows out;
    std::vector<model::UiRow> made;

    Menu() {
        data.money = 20000;
        data.fleet = fleet(2, 0, 2);
        page.open(model::Service::Fire);
        frame();
    }
    void frame() {
        out.begin();
        page.rows(out, data);
        made = out.finish();
    }
    void act(const char* name, int i = -1) {
        std::vector<model::UiField> arguments;
        if (i >= 0) {
            model::UiField f;
            f.name = "i";
            f.integer = i;
            arguments.push_back(f);
        }
        events = {};
        CHECK(page.act(name, arguments, data, events));
        frame();
    }
    std::vector<model::UiRow> table(const std::string& name) const {
        std::vector<model::UiRow> found;
        std::copy_if(made.begin(), made.end(), std::back_inserter(found),
                     [&](const model::UiRow& r) { return r.table == name; });
        return found;
    }
    static const model::UiField& field(const model::UiRow& row, std::string_view name) {
        const auto it = std::find_if(row.fields.begin(), row.fields.end(),
                                     [&](const model::UiField& f) { return f.name == name; });
        REQUIRE(it != row.fields.end());
        return *it;
    }
    std::string text(const char* name) const { return field(table("").at(0), name).text; }
    bool flag(const char* name) const { return field(table("").at(0), name).integer != 0; }
};

} // namespace

TEST_CASE("hud buy page: the list shows the service's vehicles with price and owned") {
    Menu m;
    CHECK(m.flag("buy_open"));
    CHECK(m.table("").at(0).row == ui::HudBuyPage::kValuesRow);
    const auto rows = m.table("buyunits");
    REQUIRE(rows.size() == 1); // the fleet does not list the ladder
    CHECK(Menu::field(rows[0], "price").text == "1 500");
    CHECK(Menu::field(rows[0], "owned").text == "2");
    CHECK(Menu::field(rows[0], "free").text == "2");
    CHECK(Menu::field(rows[0], "picture").text == "unit:rw.png");
    m.data.fleet = nullptr;
    m.frame();
    const auto all = m.table("buyunits");
    REQUIRE(all.size() == 2); // the hidden one stays out
    CHECK(Menu::field(all[1], "owned").text == "3");
    CHECK(Menu::field(all[1], "picture").text.empty());
    m.data.blinking_units = {"dlk"};
    m.frame();
    CHECK(Menu::field(m.table("buyunits").at(1), "blink").integer == 1);
    m.act("buyclose");
    CHECK(m.page.service() == model::Service::Count);
    CHECK_FALSE(m.flag("buy_open"));
    CHECK(m.table("buyunits").empty());
}

TEST_CASE("hud buy page: a unit opens with its crew, which can be changed") {
    Menu m;
    m.act("buyselect", 0);
    CHECK(m.page.info_unit() == "RW");
    CHECK(m.page.add_info_unit() == "RW");
    CHECK(m.flag("buy_detail"));
    CHECK(m.text("buy_cost") == "1 525");
    CHECK(m.text("buy_deployed") == "0/2");
    CHECK(m.text("buy_parking") == "2/35");
    CHECK(m.table("buyseats").size() == 2);
    CHECK(m.table("buygear").size() == 1);
    REQUIRE(m.table("buypeople").size() == 2);
    m.act("buyperson", 1);
    CHECK(m.page.info_crew() == std::vector<std::string>{"FF", "DIVER"});
    CHECK(m.text("buy_cost") == "1 565");
    m.act("buyperson", 1); // no seat left
    CHECK(m.page.info_crew().size() == 2);
    m.act("buyseat", 0);
    CHECK(m.page.info_crew() == std::vector<std::string>{"DIVER"});
    m.act("buypersoninfo", 0);
    CHECK(m.page.add_info_unit() == "FF");
    m.act("buyabout");
    CHECK(m.page.add_info_unit().empty());
    m.act("buypicture");
    CHECK(m.page.add_info_unit() == "RW");
    m.act("buyback");
    CHECK(m.page.info_unit().empty());
}

TEST_CASE("hud buy page: how many, and both send buttons") {
    Menu m;
    m.act("buyselect", 0);
    m.act("buymore");
    m.act("buymore"); // only two are at the base
    CHECK(m.text("buy_count") == "2");
    CHECK(m.text("buy_remaining") == "16 950");
    m.act("buyless");
    CHECK(m.text("buy_count") == "1");
    m.act("buymore");
    m.act("buysend", 0);
    CHECK(m.events.call_unit == "RW");
    CHECK(m.events.call_count == 2);
    CHECK_FALSE(m.events.call_to_target);
    CHECK(m.events.call_crew == std::vector<std::string>{"FF"});
    CHECK(m.events.call_crew_chosen);
    CHECK(m.page.info_unit().empty());
    m.act("buyselect", 0);
    CHECK(m.text("buy_count") == "1");
    m.act("buysend", 1);
    CHECK(m.events.call_to_target);
}

TEST_CASE("hud buy page: too little money, or none at the base, sends and buys nothing") {
    Menu m;
    m.data.money = 1000;
    m.act("buyselect", 0);
    CHECK_FALSE(m.flag("buy_can_send"));
    CHECK_FALSE(m.flag("buy_can_buy"));
    CHECK(m.flag("buy_can_sell"));
    CHECK(m.flag("buy_short"));
    m.act("buysend", 0);
    CHECK(m.events.call_unit.empty());
    m.act("buytrade", 1);
    CHECK_FALSE(m.page.modal());
    m.data.money = 20000;
    m.data.fleet = fleet(1, 1, 2);
    m.frame();
    CHECK_FALSE(m.flag("buy_can_send"));
    CHECK_FALSE(m.flag("buy_can_sell"));
}

TEST_CASE("hud buy page: buying and selling go through the dialog") {
    Menu m;
    m.act("buyselect", 0);
    m.act("buytrade", 1);
    REQUIRE(m.page.modal());
    CHECK(m.flag("buy_dialog"));
    CHECK(m.text("buy_dialog_price") == "15 000");
    m.act("buysend", 0); // the dialog takes everything
    CHECK(m.events.call_unit.empty());
    m.act("buyok");
    CHECK(m.events.buy_unit == "RW");
    CHECK_FALSE(m.page.modal());
    m.act("buytrade", 0);
    CHECK(m.text("buy_dialog_price") == "7 500");
    m.act("buycancel");
    CHECK(m.events.sell_unit.empty());
    CHECK_FALSE(m.page.modal());
    m.act("buytrade", 0);
    m.act("buyok");
    CHECK(m.events.sell_unit == "RW");
}

TEST_CASE("hud buy page: a disabled or hidden list, and units taken away") {
    Menu m;
    m.act("buyselect", 0);
    m.data.browser_disabled = true;
    m.act("buysend", 0);
    CHECK(m.events.call_unit.empty());
    CHECK(m.flag("buy_off"));
    m.data.browser_disabled = false;
    m.data.browser_hidden = true;
    m.frame();
    CHECK_FALSE(m.flag("buy_open"));
    m.data.browser_hidden = false;
    m.frame();
    CHECK(m.page.info_unit() == "RW");
    auto out_of_service = std::make_shared<ui::HudFleet>(*fleet(2, 0, 2));
    out_of_service->unavailable = {"ff"};
    m.data.fleet = out_of_service;
    m.frame();
    CHECK_FALSE(m.flag("buy_can_send"));
    auto empty = std::make_shared<ui::HudFleet>();
    empty->active = true;
    m.data.fleet = empty;
    m.frame();
    CHECK(m.page.info_unit().empty());
    m.data.service_enabled[0] = false;
    m.frame();
    CHECK(m.page.service() == model::Service::Count);
    ui::HudEvents events;
    CHECK_FALSE(m.page.act("command", {}, m.data, events));
}

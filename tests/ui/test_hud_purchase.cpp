// Free play's purchase (oe/ui/hud.hpp, hud_purchase.cpp): the info texts' markup, the money
// format, and with a fleet the buy and sell buttons, the buy dialog over everything, the seats of
// the purchase panel and the info panel beside it, on cut-down copies of the original's
// VehicleBrowser.xml, VehicleInfo.xml, AddInfo.xml and FreeplayBuySell.xml.
#include "oe/codec/legacy/ui.hpp"
#include "oe/ui/hud.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace {

using namespace oe;
using Part = ui::Hud::Part;

class TestResources final : public ui::UiResources {
  public:
    explicit TestResources(int info_height = 475) {
        add("bg", 165, 600, 1);
        add("infobg", 318, info_height, 2);
        add("addbg", 300, 475, 3);
        add("tradebg", 400, 200, 4);
        add("icon_ff", 36, 23, 5);
        add("icon_diver", 36, 23, 6);
        strings_.entries["ID_TOOLTIP_BUY"] = "Buy";
        strings_.entries["ID_FREEPLAY_BUY_PRICE"] = "Cost Price:";
    }
    const ui::UiImage* image(const std::string& path) override {
        const auto it = images_.find(path);
        return it == images_.end() ? nullptr : &it->second;
    }
    const render::UiFont* font(const std::string&) override { return nullptr; }
    const model::StringTable& strings() override { return strings_; }

  private:
    void add(const char* name, int w, int h, std::uint32_t texture) {
        std::vector<std::uint8_t> rgba(static_cast<std::size_t>(w * h * 4), 255);
        ui::UiImage img;
        img.set_alpha_from_rgba(rgba.data(), w, h);
        img.texture = texture;
        images_.emplace(name, std::move(img));
    }
    std::map<std::string, ui::UiImage, std::less<>> images_;
    model::StringTable strings_;
};

const char* kBrowser = R"(<?xml version="1.0"?>
<dialog version="1" id="Dialog_VehicleBrowser" x="0" y="0" width="165" height="600">
  <em3vehiclelist id="listVehicles" x="0" y="0" width="165" height="600" contentTopEdge="14" elementHeight="61" numDisplayElements="9">
    <element id="vehicle">
      <button id="btnSelect" x="10" y="0" width="140" height="58"/>
    </element>
  </em3vehiclelist>
  <staticbitmap id="bmpWndBackground" image="bg"/>
</dialog>)";

// VehicleInfo.xml without its texts, tooltips and most of its seats.
const char* kInfo = R"(<?xml version="1.0"?>
<dialog version="1" id="VehicleInfo" x="0" y="0" width="1024" height="768">
  <box id="box_p" x="160" y="0" width="318" height="475">
    <button id="btnIcon" x="30" y="60" width="150" height="125"/>
    <button id="btnInfo" x="304" y="207" width="15" height="76"/>
    <button id="btnCancel" x="124" y="460" width="77" height="12"/>
    <button id="btnFreeplayBuy" x="187" y="135" width="45" height="35"/>
    <button id="btnFreeplaySell" x="237" y="135" width="45" height="35"/>
    <statictext id="textPrice" x="191" y="74" width="87" height="14"/>
    <statictext id="textCount" x="76" y="365" width="23" height="13"/>
    <button id="btnCountUp" x="41" y="361" width="32" height="19"/>
    <button id="btnCountDown" x="104" y="361" width="32" height="19"/>
    <button id="btnOk" x="26" y="390" width="45" height="30"/>
    <button id="btnTargetOk" x="104" y="390" width="45" height="30"/>
    <em3simplebutton id="bntActCrewp0" x="33" y="216" width="36" height="23"/>
    <em3simplebutton id="bntActCrewp1" x="70" y="216" width="36" height="23"/>
    <em3simplebutton id="bntActCrewp2" x="107" y="216" width="36" height="23"/>
    <em3simplebutton id="bntPotCrewp0" x="33" y="304" width="36" height="23"/>
    <em3simplebutton id="bntPotCrewp1" x="70" y="304" width="36" height="23"/>
    <box id="boxFreeplay" x="0" y="430" width="318" height="30">
      <statictext id="textRemainingParkingSpace" x="10" y="0" width="60" height="13"/>
    </box>
    <staticbitmap id="bmpWndBackground" image="infobg"/>
  </box>
</dialog>)";

const char* kAddInfo = R"(<?xml version="1.0"?>
<dialog version="1" id="AddInfo" x="475" y="0" width="300" height="475">
  <button id="btnCloseAddInfo" x="270" y="5" width="20" height="20"/>
  <button id="btnScrollUp" x="270" y="100" width="20" height="20"/>
  <button id="btnScrollDown" x="270" y="400" width="20" height="20"/>
  <statictext id="textAddInfoName" x="20" y="10" width="200" height="14"/>
  <staticbitmap id="bmpWndBackground" image="addbg"/>
</dialog>)";

const char* kTrade = R"(<?xml version="1.0"?>
<dialog version="1" id="FreeplayBuySell" x="0" y="0" width="400" height="200">
  <statictext id="textObjectTitle" x="20" y="20" width="150" height="14"/>
  <statictext id="textPriceValue" x="200" y="60" width="150" height="14"/>
  <button id="btnOk" x="50" y="150" width="80" height="30"/>
  <button id="btnClose" x="250" y="150" width="80" height="30"/>
  <staticbitmap id="bmpBackground" image="tradebg"/>
</dialog>)";

model::UiDialog read(const char* xml) {
    const std::string text = xml;
    Bytes bytes(text.begin(), text.end());
    auto d = codec::legacy::read_ui_dialog(bytes, {});
    REQUIRE(d.ok());
    return std::move(*d);
}

model::UnitCatalog catalog() {
    model::UnitCatalog c;
    model::UnitEntry rw;
    rw.id = "RW";
    rw.prototype = "mod:Prototypes/rw.e4p";
    rw.price = 1500;
    rw.space = 3;
    rw.crew = {{"FF", 1}};
    rw.optional_crew = {"DIVER"};
    c.units.push_back(rw);
    model::UnitEntry ff;
    ff.id = "FF";
    ff.vehicle = false;
    ff.price = 25;
    ff.icon_images = {"icon_ff", "", ""};
    c.units.push_back(ff);
    model::UnitEntry diver;
    diver.id = "DIVER";
    diver.vehicle = false;
    diver.price = 40;
    diver.icon_images = {"icon_diver", "", ""};
    c.units.push_back(diver);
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

ui::HudEvents frame(ui::Hud& hud, const ui::HudData& data, const ui::HudInput& in = {}) {
    return hud.update(in, data, 1024, 768);
}

ui::HudEvents click(ui::Hud& hud, const ui::HudData& data, float x, float y, bool right = false) {
    ui::HudInput in;
    in.mouse_x = x;
    in.mouse_y = y;
    (right ? in.right_down : in.left_down) = true;
    (right ? in.right_pressed : in.left_pressed) = true;
    frame(hud, data, in);
    in.left_down = in.left_pressed = in.right_down = in.right_pressed = false;
    (right ? in.right_released : in.left_released) = true;
    return frame(hud, data, in);
}

ui::HudEvents click(ui::Hud& hud, const ui::HudData& data, const render::UiRect& r, bool right = false) {
    REQUIRE(r.x1 > r.x0);
    return click(hud, data, (r.x0 + r.x1) / 2, (r.y0 + r.y1) / 2, right);
}

ui::HudEvents click_info(ui::Hud& hud, const ui::HudData& data, const char* id, bool right = false) {
    return click(hud, data, hud.element_rect(Part::VehicleInfo, id), right);
}

ui::HudDialogs dialogs() {
    ui::HudDialogs d;
    d.vehicle_browser = read(kBrowser);
    d.vehicle_info = read(kInfo);
    d.add_info = read(kAddInfo);
    d.buy_sell = read(kTrade);
    return d;
}

// The fire list open and the purchase panel on the RW; one owned, at the base; two free spaces.
struct Fixture {
    TestResources res;
    model::UnitCatalog units = catalog();
    ui::Hud hud{dialogs(), res, &units};
    ui::HudData data;

    Fixture() {
        data.money = 20000;
        data.fleet = fleet(1, 0, 2);
        hud.open_service(model::Service::Fire);
        frame(hud, data);
        REQUIRE(hud.open_info("RW"));
        frame(hud, data);
    }
};

} // namespace

TEST_CASE("hud purchase: info texts' colours, links and line breaks") {
    const std::string mark = "\xC2\xA7";
    const std::string text = "The " + mark + "(2)" + mark + "water tender" + mark + "(-1)" + mark +
                             " carries\\na " + mark + "{POI_HOSPITAL}" + mark + "hose" + mark + "{}" + mark +
                             ".\n" + mark + "x" + mark;
    using Run = ui::InfoTextRun;
    const std::vector<Run> expected{
        Run{"The ", -1, "", false},  Run{"water tender", 2, "", false}, Run{" carries", -1, "", false},
        Run{"", -1, "", true},       Run{"a ", -1, "", false},          Run{"hose", -1, "POI_HOSPITAL", false},
        Run{".", -1, "", false},     Run{"", -1, "", true},             Run{"x", -1, "", false},
    };
    CHECK(ui::parse_info_text(text) == expected);
    CHECK(ui::parse_info_text("") == std::vector<Run>{});
    // Without the second marks, as the base game's texts are.
    const std::vector<Run> bare{Run{"to ", -1, "", false}, Run{"remove", 2, "POI_RTW_01", false},
                                Run{" the injured", -1, "", false}};
    CHECK(ui::parse_info_text("to " + mark + "(2)" + mark + "{POI_RTW_01}remove" + mark + "{}" + mark +
                              "(-1) the injured") == bare);
    CHECK(ui::parse_info_text("50" + mark + " off") == std::vector<Run>{Run{"50 off", -1, "", false}});
}

TEST_CASE("hud purchase: money as the original writes it") {
    CHECK(ui::money_text(75000) == "75.000,-");
    CHECK(ui::money_text(2525) == "2.525,-");
    CHECK(ui::money_text(0) == "0,-");
    CHECK(ui::money_text(-2000) == "-2.000,-");
    CHECK(ui::money_text(1234567) == "1.234.567,-");
}

TEST_CASE("hud purchase: the list and its panel fit above the navigator and keep rows clickable") {
    model::UnitCatalog units;
    for (int i = 0; i < 9; ++i) {
        auto& unit = units.units.emplace_back();
        unit.id = "unit" + std::to_string(i);
        unit.prototype = unit.id;
    }
    for (const int info_height : {475, 650}) {
        CAPTURE(info_height);
        TestResources res(info_height);
        auto d = dialogs();
        d.navigator = read(R"(<dialog version="1" id="navigator" width="630" height="168"/>)");
        ui::Hud hud(std::move(d), res, &units);
        ui::HudData data;
        hud.open_service(model::Service::Fire);
        for (const float scale : {1.0f, 1.25f, 1.5f}) {
            CAPTURE(scale);
            hud.set_ui_scale(scale);
            REQUIRE(hud.open_info(""));
            frame(hud, data);
            const auto list = hud.element_rect(Part::VehicleBrowser, "listVehicles");
            REQUIRE_FALSE(list.empty());
            const float k = list.height() / 600;
            const float bottom = hud.screen_rect(Part::Navigator).y0;
            CHECK(list.y0 >= 0);
            CHECK(list.y1 <= bottom + 0.001f);
            // The first and last of nine rows, each 61 high below the 14-pixel inset.
            click(hud, data, list.x0 + 80 * k, list.y0 + 44 * k);
            REQUIRE(hud.info_unit() == "unit0");
            CHECK(hud.element_rect(Part::VehicleBrowser, "listVehicles") == list);
            const auto info = hud.screen_rect(Part::VehicleInfo);
            CHECK(info.y0 == doctest::Approx(list.y0));
            CHECK(info.y1 <= bottom + 0.001f);
            CHECK(info.height() == doctest::Approx(static_cast<float>(info_height) * k));
            CHECK(info.x0 == doctest::Approx(160 * k));
            click(hud, data, list.x0 + 80 * k, list.y0 + (44 + 8 * 61) * k);
            CHECK(hud.info_unit() == "unit8");
        }
    }
}

TEST_CASE("hud purchase: hiding the browser suppresses overlays and cancels pending confirmation") {
    Fixture f;
    REQUIRE(f.hud.add_info_unit() == "RW");
    click_info(f.hud, f.data, "btnFreeplayBuy");
    REQUIRE(f.hud.trade() == ui::Hud::Trade::Buy);
    const auto ok = f.hud.trade_rect("btnOk");
    REQUIRE_FALSE(ok.empty());
    ui::HudInput in;
    in.mouse_x = (ok.x0 + ok.x1) / 2;
    in.mouse_y = (ok.y0 + ok.y1) / 2;
    in.left_pressed = in.left_down = true;
    frame(f.hud, f.data, in);
    f.data.browser_hidden = true;
    in.left_pressed = false;
    frame(f.hud, f.data, in);
    CHECK(f.hud.screen_rect(Part::VehicleBrowser).empty());
    CHECK(f.hud.screen_rect(Part::VehicleInfo).empty());
    CHECK(f.hud.add_info_rect("btnCloseAddInfo").empty());
    CHECK(f.hud.trade_rect("btnOk").empty());
    CHECK_FALSE(f.hud.captures_mouse());
    render::UiDrawList list;
    f.hud.draw(list, 0);
    CHECK(list.empty());

    f.data.browser_hidden = false;
    in.left_down = false;
    in.left_released = true;
    CHECK(frame(f.hud, f.data, in).buy_unit.empty());
    CHECK(f.hud.trade() == ui::Hud::Trade::None);
    CHECK_FALSE(f.hud.screen_rect(Part::VehicleBrowser).empty());
    CHECK(f.hud.info_unit() == "RW");
    CHECK(f.hud.add_info_unit() == "RW");
    CHECK(click_info(f.hud, f.data, "btnOk").call_unit == "RW");
}

TEST_CASE("hud purchase: buying asks in a dialog that takes every click until it closes") {
    Fixture f;
    // The buy button names its price.
    ui::HudInput hover;
    const render::UiRect buy = f.hud.element_rect(Part::VehicleInfo, "btnFreeplayBuy");
    hover.mouse_x = (buy.x0 + buy.x1) / 2;
    hover.mouse_y = (buy.y0 + buy.y1) / 2;
    frame(f.hud, f.data, hover);
    CHECK(f.hud.tooltip() == "Buy Cost Price: 15.000,-");

    ui::HudEvents ev = click_info(f.hud, f.data, "btnFreeplayBuy");
    CHECK(ev.buy_unit.empty());
    REQUIRE(f.hud.trade() == ui::Hud::Trade::Buy);
    // Under the dialog, nothing reacts and the world gets no mouse.
    ev = click_info(f.hud, f.data, "btnOk");
    CHECK(ev.call_unit.empty());
    CHECK(f.hud.captures_mouse());
    ev = click(f.hud, f.data, 900, 700);
    CHECK(f.hud.captures_mouse());
    CHECK(f.hud.trade() == ui::Hud::Trade::Buy);

    // Cancel closes it; Buy confirms.
    click(f.hud, f.data, f.hud.trade_rect("btnClose"));
    CHECK(f.hud.trade() == ui::Hud::Trade::None);
    CHECK(f.hud.trade_rect("btnOk").x1 <= f.hud.trade_rect("btnOk").x0);
    click_info(f.hud, f.data, "btnFreeplayBuy");
    ev = click(f.hud, f.data, f.hud.trade_rect("btnOk"));
    CHECK(ev.buy_unit == "RW");
    CHECK(ev.sell_unit.empty());
    CHECK(f.hud.trade() == ui::Hud::Trade::None);

    // Not without the money or a free space.
    f.data.money = 1000;
    frame(f.hud, f.data);
    click_info(f.hud, f.data, "btnFreeplayBuy");
    CHECK(f.hud.trade() == ui::Hud::Trade::None);
    f.data.money = 20000;
    f.data.fleet = fleet(1, 0, 0);
    frame(f.hud, f.data);
    click_info(f.hud, f.data, "btnFreeplayBuy");
    CHECK(f.hud.trade() == ui::Hud::Trade::None);
}

TEST_CASE("hud purchase: only a vehicle at the base can be sold or sent") {
    Fixture f;
    f.data.fleet = fleet(1, 1, 2); // the one owned is on the map
    frame(f.hud, f.data);
    click_info(f.hud, f.data, "btnFreeplaySell");
    CHECK(f.hud.trade() == ui::Hud::Trade::None);
    ui::HudEvents ev = click_info(f.hud, f.data, "btnOk");
    CHECK(ev.call_unit.empty());
    CHECK(f.hud.info_unit() == "RW");

    f.data.fleet = fleet(2, 1, 2);
    frame(f.hud, f.data);
    click_info(f.hud, f.data, "btnFreeplaySell");
    REQUIRE(f.hud.trade() == ui::Hud::Trade::Sell);
    ev = click(f.hud, f.data, f.hud.trade_rect("btnOk"));
    CHECK(ev.sell_unit == "RW");
    CHECK(ev.buy_unit.empty());

    // One at the base: no more than one is sent, with its crew.
    click_info(f.hud, f.data, "btnCountUp");
    ev = click_info(f.hud, f.data, "btnOk");
    CHECK(ev.call_unit == "RW");
    CHECK(ev.call_count == 1);
    CHECK(ev.call_crew_chosen);
    CHECK(ev.call_crew == std::vector<std::string>{"FF"});
}

TEST_CASE("hud purchase: persons get in and out of the seats; a right click describes them") {
    Fixture f;
    CHECK(f.hud.info_crew() == std::vector<std::string>{"FF"});
    // The info panel beside the purchase panel shows the vehicle.
    CHECK(f.hud.add_info_unit() == "RW");
    CHECK(f.hud.add_info_rect("btnCloseAddInfo").x0 >= f.hud.screen_rect(Part::VehicleInfo).x1 - 4);

    click_info(f.hud, f.data, "bntPotCrewp1"); // a diver gets in
    click_info(f.hud, f.data, "bntPotCrewp0"); // and a firefighter
    CHECK(f.hud.info_crew() == std::vector<std::string>{"FF", "DIVER", "FF"});
    click_info(f.hud, f.data, "bntPotCrewp1"); // three seats: full
    CHECK(f.hud.info_crew().size() == 3);
    click_info(f.hud, f.data, "bntActCrewp0"); // the first gets out
    CHECK(f.hud.info_crew() == std::vector<std::string>{"DIVER", "FF"});

    click_info(f.hud, f.data, "bntPotCrewp1", true);
    CHECK(f.hud.add_info_unit() == "DIVER");
    CHECK(f.hud.info_crew().size() == 2); // describing seats no one
    click_info(f.hud, f.data, "btnIcon");
    CHECK(f.hud.add_info_unit() == "RW");

    // Its close button closes it, the info button opens it again; it takes the clicks on it.
    const ui::HudEvents ev = click(f.hud, f.data, f.hud.add_info_rect("btnCloseAddInfo"));
    CHECK(ev.call_unit.empty());
    CHECK(f.hud.add_info_unit().empty());
    click_info(f.hud, f.data, "btnInfo");
    CHECK(f.hud.add_info_unit() == "RW");

    // The crew chosen goes with the vehicle.
    const ui::HudEvents sent = click_info(f.hud, f.data, "btnTargetOk");
    CHECK(sent.call_unit == "RW");
    CHECK(sent.call_to_target);
    CHECK(sent.call_crew == std::vector<std::string>{"DIVER", "FF"});
    CHECK(f.hud.info_unit().empty());
    CHECK(f.hud.add_info_unit().empty()); // closes with the purchase panel
}

TEST_CASE("hud purchase: without a fleet there is nothing to buy or sell, and sending is as before") {
    Fixture f;
    f.data.fleet = nullptr;
    frame(f.hud, f.data);
    click_info(f.hud, f.data, "btnFreeplayBuy");
    CHECK(f.hud.trade() == ui::Hud::Trade::None);
    click_info(f.hud, f.data, "btnFreeplaySell");
    CHECK(f.hud.trade() == ui::Hud::Trade::None);
    const ui::HudEvents ev = click_info(f.hud, f.data, "btnOk");
    CHECK(ev.call_unit == "RW");
}

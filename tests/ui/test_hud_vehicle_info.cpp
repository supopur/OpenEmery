// The purchase panel of the HUD (oe/ui/hud.hpp): a unit picked in the vehicle list opens
// VehicleInfo.xml beside it, whose send buttons buy the unit, on cut-down copies of the original's
// VehicleBrowser.xml and VehicleInfo.xml.
#include "oe/codec/legacy/ui.hpp"
#include "oe/ui/hud.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace {

using namespace oe;
using Part = ui::Hud::Part;

constexpr std::uint32_t kPortraitTexture = 10, kCrewTexture = 11, kOptionalCrewTexture = 12;

class TestResources final : public ui::UiResources {
  public:
    TestResources() {
        add("bg", 165, 600, 1);
        add("infobg", 318, 475, 2);
        add("white", 4, 4, 3);
        add("big_rw", 128, 96, kPortraitTexture);
        add("icon_ff", 36, 23, kCrewTexture);
        add("icon_diver", 36, 23, kOptionalCrewTexture);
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
  <button id="btnClose" x="152" y="229" width="13" height="93"/>
  <em3vehiclelist id="listVehicles" x="0" y="0" width="165" height="600" contentTopEdge="14" elementHeight="61" numDisplayElements="4">
    <prev id="btnUp" x="14" y="563" width="31" height="19"/>
    <next id="btnDown" x="95" y="563" width="31" height="19"/>
    <element id="vehicle">
      <button id="btnSelect" x="10" y="0" width="140" height="58"/>
    </element>
  </em3vehiclelist>
  <staticbitmap id="bmpWndBackground" image="bg"/>
</dialog>)";

// The original's VehicleInfo.xml without its texts and tooltips.
const char* kInfo = R"(<?xml version="1.0"?>
<dialog version="1" id="VehicleInfo" x="0" y="0" width="1024" height="768">
  <box id="box_p" x="160" y="0" width="318" height="475">
    <button id="btnIcon" x="30" y="60" width="150" height="125"/>
    <button id="btnInfo" x="304" y="207" width="15" height="76"/>
    <button id="btnCancel" x="124" y="460" width="77" height="12"/>
    <button id="btnFreeplayBuy" x="187" y="135" width="45" height="35"/>
    <staticbitmap id="overlay" image="white" x="19" y="273" width="1024" height="768"/>
    <statictext id="textPrice" x="191" y="74" width="87" height="14"/>
    <statictext id="textCount" x="76" y="365" width="23" height="13"/>
    <button id="btnCountUp" x="41" y="361" width="32" height="19"/>
    <button id="btnCountDown" x="104" y="361" width="32" height="19"/>
    <button id="btnOk" x="26" y="390" width="45" height="30"/>
    <button id="btnTargetOk" x="104" y="390" width="45" height="30"/>
    <em3simplebutton id="bntActCrewp0" x="33" y="216" width="36" height="23"/>
    <em3simplebutton id="bntActCrewp1" x="70" y="216" width="36" height="23"/>
    <em3simplebutton id="bntPotCrewp0" x="33" y="304" width="36" height="23"/>
    <em3simplebutton id="bntPotCrewp1" x="70" y="304" width="36" height="23"/>
    <modelpreview id="v_bitmap_p" x="33" y="62" width="143" height="118"/>
    <staticbitmap id="bmpWndBackground" image="infobg"/>
  </box>
  <staticbitmap id="bmpPauseOverlay" image="white" x="0" y="0" width="1024" height="768"/>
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
    rw.portrait = "big_rw";
    rw.crew = {{"FF", 1}};
    rw.optional_crew = {"DIVER"};
    c.units.push_back(rw);
    model::UnitEntry lst;
    lst.id = "BFE_ALL";
    lst.prototype = "mod:Prototypes/lst.e4p";
    lst.count = 2; // at most two at once
    c.units.push_back(lst);
    model::UnitEntry ff;
    ff.id = "FF";
    ff.vehicle = false;
    ff.icon_images = {"icon_ff", "", ""};
    c.units.push_back(ff); // no prototype in free play: not listed
    model::UnitEntry diver;
    diver.id = "DIVER";
    diver.vehicle = false;
    diver.icon_images = {"icon_diver", "", ""};
    c.units.push_back(diver);
    return c;
}

ui::HudEvents frame(ui::Hud& hud, const ui::HudData& data, const ui::HudInput& in = {}) {
    return hud.update(in, data, 1024, 768);
}

// A left click at a point: down in one frame, up in the next. The events of the release.
ui::HudEvents click(ui::Hud& hud, const ui::HudData& data, float x, float y) {
    ui::HudInput in;
    in.mouse_x = x;
    in.mouse_y = y;
    in.left_down = in.left_pressed = true;
    frame(hud, data, in);
    in.left_down = in.left_pressed = false;
    in.left_released = true;
    return frame(hud, data, in);
}

ui::HudEvents click(ui::Hud& hud, const ui::HudData& data, const render::UiRect& r) {
    REQUIRE(r.x1 > r.x0);
    return click(hud, data, (r.x0 + r.x1) / 2, (r.y0 + r.y1) / 2);
}

// The list's row `row`, in screen pixels.
ui::HudEvents click_row(ui::Hud& hud, const ui::HudData& data, int row) {
    const render::UiRect list = hud.element_rect(Part::VehicleBrowser, "listVehicles");
    return click(hud, data, list.x0 + 80, list.y0 + 14 + 61.0f * static_cast<float>(row) + 30);
}

int quads(const render::UiDrawList& list, std::uint32_t texture) {
    int n = 0;
    for (const render::UiBatch& b : list.batches) {
        n += b.texture == texture ? static_cast<int>(b.index_count / 6) : 0;
    }
    return n;
}

} // namespace

TEST_CASE("hud vehicle list: wheel steps, page buttons and picked rows share the dialog layout") {
    TestResources res;
    model::UnitCatalog units;
    for (int i = 0; i < 10; ++i) {
        auto& unit = units.units.emplace_back();
        unit.id = "unit" + std::to_string(i);
        unit.prototype = unit.id;
    }
    ui::HudDialogs dialogs;
    dialogs.vehicle_browser = read(kBrowser);
    ui::Hud hud(std::move(dialogs), res, &units);
    ui::HudData data;
    hud.open_service(model::Service::Fire);
    frame(hud, data);
    const auto list = hud.element_rect(Part::VehicleBrowser, "listVehicles");
    ui::HudInput in;
    in.mouse_x = list.x0 + 80;
    in.mouse_y = list.y0 + 44;
    in.wheel = -1;
    frame(hud, data, in);
    CHECK(click_row(hud, data, 0).call_unit == "unit1");
    click(hud, data, hud.element_rect(Part::VehicleBrowser, "btnDown"));
    CHECK(click_row(hud, data, 0).call_unit == "unit5");
    click(hud, data, hud.element_rect(Part::VehicleBrowser, "btnDown"));
    CHECK(click_row(hud, data, 3).call_unit == "unit9");
    click(hud, data, hud.element_rect(Part::VehicleBrowser, "btnUp"));
    CHECK(click_row(hud, data, 0).call_unit == "unit2");
    in.wheel = 1;
    frame(hud, data, in);
    CHECK(click_row(hud, data, 0).call_unit == "unit1");
}

TEST_CASE("hud purchase panel: a unit of the list opens it, and its send buttons buy") {
    TestResources res;
    const model::UnitCatalog units = catalog();
    ui::HudDialogs dialogs;
    dialogs.vehicle_browser = read(kBrowser);
    dialogs.vehicle_info = read(kInfo);
    ui::Hud hud(std::move(dialogs), res, &units);
    ui::HudData data;
    data.money = 10000;
    frame(hud, data);
    CHECK(hud.info_unit().empty());
    CHECK(hud.screen_rect(Part::VehicleInfo).x1 <= hud.screen_rect(Part::VehicleInfo).x0); // not shown

    hud.open_service(model::Service::Fire);
    frame(hud, data);
    // A click on the first unit opens its panel and buys nothing yet.
    ui::HudEvents ev = click_row(hud, data, 0);
    CHECK(ev.call_unit.empty());
    CHECK(hud.info_unit() == "RW");
    const render::UiRect browser = hud.screen_rect(Part::VehicleBrowser);
    const render::UiRect info = hud.screen_rect(Part::VehicleInfo);
    CHECK(info.x0 == doctest::Approx(160)); // right of the list, where the dialog's box starts
    CHECK(info.y0 == doctest::Approx(browser.y0));

    // Its picture and crew: the vehicle's big picture, one firefighter in a seat, and the person
    // types it can seat: firefighters and divers.
    render::UiDrawList list;
    hud.draw(list, 0);
    CHECK(quads(list, kPortraitTexture) == 1);
    CHECK(quads(list, kCrewTexture) == 2);
    CHECK(quads(list, kOptionalCrewTexture) == 1);
    // A rendered vehicle replaces only the portrait and keeps the button's clip and click target.
    REQUIRE(hud.preview_vehicle());
    CHECK(hud.preview_vehicle()->id == "RW");
    const auto icon = hud.element_rect(Part::VehicleInfo, "btnIcon");
    constexpr std::uint32_t view = 1234;
    hud.set_vehicle_preview(view);
    list.clear();
    hud.draw(list, 0);
    CHECK(quads(list, view) == 1);
    CHECK(quads(list, kPortraitTexture) == 0);
    CHECK(quads(list, kCrewTexture) == 2);
    for (const auto& batch : list.batches) {
        if (batch.texture != view) continue;
        for (auto k = batch.first_index; k < batch.first_index + batch.index_count; ++k) {
            const auto& v = list.vertices[list.indices[k]];
            CHECK(v.x >= icon.x0);
            CHECK(v.x <= icon.x1);
            CHECK(v.y >= icon.y0);
            CHECK(v.y <= icon.y1);
        }
    }
    hud.set_vehicle_preview(0);
    list.clear();
    hud.draw(list, 0);
    CHECK(quads(list, kPortraitTexture) == 1);
    CHECK(quads(list, view) == 0);
    CHECK(hud.info_crew() == std::vector<std::string>{"FF"});
    // The screen-wide pause overlay is hidden: the world keeps the mouse beside the panels.
    frame(hud, data, [] {
        ui::HudInput in;
        in.mouse_x = 900;
        in.mouse_y = 700;
        return in;
    }());
    CHECK_FALSE(hud.captures_mouse());

    // Three of them, sent from the entry.
    click(hud, data, hud.element_rect(Part::VehicleInfo, "btnCountUp"));
    click(hud, data, hud.element_rect(Part::VehicleInfo, "btnCountUp"));
    ev = click(hud, data, hud.element_rect(Part::VehicleInfo, "btnOk"));
    CHECK(ev.call_unit == "RW");
    CHECK(ev.call_count == 3);
    CHECK_FALSE(ev.call_to_target);
    CHECK(ev.call_crew_chosen);
    CHECK(ev.call_crew == std::vector<std::string>{"FF"});
    CHECK(hud.info_unit().empty()); // sending closes it

    // The second unit, at most two at once, sent to a target.
    click_row(hud, data, 1);
    REQUIRE(hud.info_unit() == "BFE_ALL");
    for (int i = 0; i < 4; ++i) {
        click(hud, data, hud.element_rect(Part::VehicleInfo, "btnCountUp"));
    }
    click(hud, data, hud.element_rect(Part::VehicleInfo, "btnCountDown"));
    ev = click(hud, data, hud.element_rect(Part::VehicleInfo, "btnTargetOk"));
    CHECK(ev.call_unit == "BFE_ALL");
    CHECK(ev.call_count == 1);
    CHECK(ev.call_to_target);

    // Cancel closes it; so does closing the list or changing the service.
    click_row(hud, data, 0);
    ev = click(hud, data, hud.element_rect(Part::VehicleInfo, "btnCancel"));
    CHECK(ev.call_unit.empty());
    CHECK(hud.info_unit().empty());
    CHECK_FALSE(hud.preview_vehicle());
    CHECK(hud.open_info("RW"));
    CHECK_FALSE(hud.open_info("FF")); // not in the list (no free play prototype)
    hud.open_service(model::Service::Police);
    CHECK(hud.info_unit().empty());
}

TEST_CASE("hud purchase panel: without VehicleInfo.xml a unit of the list is bought at once") {
    TestResources res;
    const model::UnitCatalog units = catalog();
    ui::HudDialogs dialogs;
    dialogs.vehicle_browser = read(kBrowser);
    ui::Hud hud(std::move(dialogs), res, &units);
    ui::HudData data;
    hud.open_service(model::Service::Fire);
    frame(hud, data);
    const ui::HudEvents ev = click_row(hud, data, 1);
    CHECK(ev.call_unit == "BFE_ALL");
    CHECK(ev.call_count == 1);
    CHECK_FALSE(ev.call_to_target);
    CHECK(hud.info_unit().empty());
}

TEST_CASE("hud purchase panel: ordinary send also requests a point for target-only units") {
    TestResources res;
    auto units = catalog();
    units.units.front().target_only = true;
    ui::HudDialogs dialogs;
    dialogs.vehicle_browser = read(kBrowser);
    dialogs.vehicle_info = read(kInfo);
    ui::Hud hud(std::move(dialogs), res, &units);
    ui::HudData data;
    data.money = 10000;
    hud.open_service(model::Service::Fire);
    frame(hud, data);
    click_row(hud, data, 0);
    const auto ev = click(hud, data, hud.element_rect(Part::VehicleInfo, "btnOk"));
    CHECK(ev.call_unit == "RW");
    CHECK(ev.call_to_target);
}

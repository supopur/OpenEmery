#include "oe/codec/legacy/ui.hpp"

#include <doctest/doctest.h>

#include <map>
#include <string>

using namespace oe;
using namespace oe::codec::legacy;

namespace {

Bytes bytes_of(const std::string& s) {
    return Bytes(s.begin(), s.end());
}

// A file system made of strings, for style sheets, tables and units.
FileReader files(std::map<std::string, std::string> f) {
    return [f = std::move(f)](const std::string& path) -> std::optional<Bytes> {
        const auto it = f.find(path);
        return it == f.end() ? std::nullopt : std::optional<Bytes>(bytes_of(it->second));
    };
}

} // namespace

TEST_CASE("ui xml: colours") {
    CHECK(parse_ui_color("ff8000") == model::UiColor{255, 128, 0, 255});
    CHECK(parse_ui_color("00ff00:80") == model::UiColor{0, 255, 0, 128});
    CHECK(parse_ui_color(" FFFFFF:ff ") == model::UiColor{255, 255, 255, 255});
    CHECK_FALSE(parse_ui_color("red").has_value());
    CHECK_FALSE(parse_ui_color("ff00").has_value());
}

TEST_CASE("ui xml: button images accept doubled mount separators") {
    const auto d = read_ui_dialog(bytes_of(R"(
        <dialog id="test">
          <togglebutton id="siren">
            <normal image="mod::UI/Off.png"/>
            <true image="mod::UI/On.png"/>
            <false image="base:UI/icon.png"/>
          </togglebutton>
          <staticbitmap id="other" image="note::path"/>
        </dialog>)"), {});
    REQUIRE(d);
    const auto* button = d->root.child("siren");
    REQUIRE(button);
    const auto& states = button->states;
    CHECK(states.at(static_cast<std::size_t>(model::UiState::Normal)).value().image == "mod:UI/Off.png");
    CHECK(states.at(static_cast<std::size_t>(model::UiState::Checked)).value().image == "mod:UI/On.png");
    CHECK(states.at(static_cast<std::size_t>(model::UiState::Unchecked)).value().image == "base:UI/icon.png");
    CHECK(d->root.child("other")->look.image == "note::path");
}

TEST_CASE("ui xml: templates apply in call order, the element's own attributes win") {
    const auto read = files({{"base:UI/sheet.xml", R"(<stylesheet>
        <define id="big" font="base:Fonts/a" textmargintop="5" charspaceh="-40"/>
        <define id="red" color="ff0000" call="big"/>
      </stylesheet>)"}});
    auto d = read_ui_dialog(bytes_of(R"(<?xml version="1.0"?>
      <dialog id="d" x="1" y="2" width="300" height="200">
        <stylesheet file="base:UI/sheet.xml"/>
        <define id="local" textmargintop="7"/>
        <statictext id="a" call="red" textmargintop="4" x="10" x="20"/>
        <statictext id="b" call="red;local"/>
        <statictext id="c" call="missing"/>
        <togglebutton id="t" width="10" height="10" tooltip="ID_X" canbepicked="false" useClipping="false" foo="bar">
          <normal image="n.dds"/>
          <true image="t.dds" imagecolor="ffffff:80"/>
          <false image="f.dds"/>
        </togglebutton>
        <radarthing call="local" imagecolor="00ff00"/>
      </dialog>)"),
                            read);
    REQUIRE(d.ok());
    const auto& root = d->root;
    CHECK(root.kind == model::UiKind::Dialog);
    CHECK(root.width == 300);
    const auto* a = root.child("a");
    REQUIRE(a);
    CHECK(a->kind == model::UiKind::Text);
    CHECK(a->look.font == "base:Fonts/a");
    CHECK(a->look.margin_top == 4);          // own attribute over the template's 5
    CHECK(a->look.char_spacing == doctest::Approx(-4.0f)); // tenths of a pixel
    CHECK(a->look.text_color == model::UiColor{255, 0, 0, 255});
    CHECK(a->x == 20); // the last of a repeated attribute
    const auto* b = root.child("B"); // ids ignore ASCII case
    REQUIRE(b);
    CHECK(b->look.margin_top == 7); // the later template wins
    CHECK_FALSE(d->warnings.empty()); // "missing" is reported
    const auto* t = root.child("t");
    REQUIRE(t);
    CHECK(t->kind == model::UiKind::ToggleButton);
    CHECK_FALSE(t->pickable);
    CHECK_FALSE(t->clip_children);
    CHECK(t->tooltip == "ID_X");
    REQUIRE(t->attribute("foo"));
    CHECK(*t->attribute("FOO") == "bar");
    const auto& checked = t->states[static_cast<std::size_t>(model::UiState::Checked)];
    REQUIRE(checked);
    CHECK(checked->image == "t.dds");
    CHECK(checked->image_color == model::UiColor{255, 255, 255, 128});
    CHECK(t->states[static_cast<std::size_t>(model::UiState::Unchecked)]->image == "f.dds");
    // Unknown elements are styles: looks for the game to use, not drawn.
    REQUIRE(root.children.size() == 5);
    CHECK(root.children[4].kind == model::UiKind::Style);
    CHECK(root.children[4].type == "radarthing");
    CHECK(root.find("t") == t);
}

TEST_CASE("ui xml: text tables from the manifest, later tables win") {
    const auto read = files({
        {"mod:Specs/metastrings.xml",
         R"(<meta><file name="lang:gui.xml"/><file name="mod:Strings/extra.xml"/><file name="lang:gui.xml"/>
            <file name="lang:missing.xml"/></meta>)"},
        {"mod:Lang/us/gui.xml", R"(<strings><string name="ID_A">Alpha</string><string name="ID_B">Beta</string></strings>)"},
        // A backslash in the last closing tag must not discard the table.
        {"mod:Strings/extra.xml", R"(<strings><string name="ID_B">Bravo</string><\strings>)" "\r\n"},
    });
    std::vector<std::string> warnings;
    const auto t = load_string_tables(read, "us", &warnings);
    CHECK(t.text("ID_A") == "Alpha");
    CHECK(t.text("ID_B") == "Bravo");
    CHECK(t.text("literal") == "literal");
    REQUIRE(warnings.size() == 1); // missing.xml

    model::StringTable invalid;
    CHECK_FALSE(read_string_table(bytes_of(R"(<strings><string name="id">text</string><\other>)"), invalid));
    CHECK_FALSE(read_string_table(bytes_of(R"(<strings><string name="id">text<\string></strings>)"), invalid));
    CHECK(invalid.entries.empty());
}

TEST_CASE("ui xml: the unit catalogue from the Units folders and portraits") {
    const auto read = files({
        {"mod:Units/Vehicles/Fire Department/02LF/unit.xml",
         R"(<unit id="LF"><freeplay><missions value="1"><prototype name="mod:Prototypes/Vehicles/lf.e4p"/>
            <sendmode value="2"/><price value="2500"/><count value="3"/><space value="6"/><loadspace value="2"/><personnel><unit id="DOC">
            <defaultcount value="2"/></unit><unit id="DIVER"/></personnel></missions></freeplay></unit>)"},
        {"mod:Units/Vehicles/Fire Department/01ELW/unit.xml",
         R"(<unit id="ELW"><freeplay><missions value="1"><prototypes><prototype name="elw1.e4p" level="1"/>
            <prototype name="elw2.e4p" level="2"/></prototypes><price value="1500"/></missions></freeplay></unit>)"},
        {"mod:Units/Personnel/Ambulance/01Doc/unit.xml",
         R"(<unit id="DOC"><freeplay><missions value="1"><prototype name="doc.e4p"/></missions></freeplay></unit>)"},
        {"mod:Specs/portraits.xml",
         R"(<portraits><portrait prototype="mod:Prototypes\Vehicles\LF.e4p" unit="lf" text="ID_LF"/>
            <portrait prototype="doc.e4p" unit="DOC" big="male"/></portraits>)"},
    });
    const std::vector<std::string> list = {
        "Units/Vehicles/Fire Department/02LF/unit.xml", "Units/Vehicles/Fire Department/02LF/browser_on.dds",
        "Units/Vehicles/Fire Department/02LF/big.dds",  "Units/Vehicles/Fire Department/01ELW/unit.xml",
        "Units/Personnel/Ambulance/01Doc/unit.xml",     "Units/Personnel/Ambulance/01Doc/big_male.dds",
        "Units/Personnel/Ambulance/01Doc/browser_male_on.dds",
        "Units/Personnel/Ambulance/01Doc/big_fem.dds",  "Units/Personnel/Ambulance/01Doc/portr_male_on.dds",
        "Units/Personnel/Ambulance/01Doc/icon_male_on.dds", "Units/Personnel/Ambulance/01Doc/icon_fem_on.dds"};
    const auto c = load_unit_catalog(list, read);
    REQUIRE(c.units.size() == 3);
    CHECK(c.units[0].id == "ELW"); // folder name order
    CHECK(c.units[0].prototype == "elw1.e4p");
    CHECK(c.units[1].id == "LF");
    CHECK(c.units[1].price == 2500);
    CHECK(c.units[1].target_only);
    CHECK_FALSE(c.units[0].target_only);
    CHECK(c.units[1].count == 3);
    CHECK(c.units[1].space == 6);
    CHECK(c.units[1].load_space == 2);
    CHECK(c.units[0].load_space == 0);
    CHECK(c.units[1].crew == std::vector<model::UnitEntry::Crew>{{"DOC", 2}});
    CHECK(c.units[1].optional_crew == std::vector<std::string>{"DIVER"});
    CHECK(c.find("doc") == &c.units[2]);
    CHECK(c.find("nobody") == nullptr);
    CHECK(c.units[1].button_images[0] == "mod:Units/Vehicles/Fire Department/02LF/browser_on.dds");
    CHECK(c.units[2].service == model::Service::Ambulance);
    CHECK_FALSE(c.units[2].vehicle);
    CHECK(c.units[2].button_images[0].empty()); // the list shows the first variant, "fem"
    CHECK(c.portrait_image("mod:Prototypes/Vehicles/lf.e4p") == "mod:Units/Vehicles/Fire Department/02LF/big.dds");
    CHECK(c.portrait_image("doc.e4p") == "mod:Units/Personnel/Ambulance/01Doc/big_male.dds");
    CHECK(c.portrait_image("nothing.e4p").empty());
    // The seat picture is the person's own variant, with room for the health bar if there is one.
    CHECK(c.seat_images("doc.e4p")[0] == "mod:Units/Personnel/Ambulance/01Doc/portr_male_on.dds");
    CHECK(c.seat_images("nothing.e4p")[0].empty());
    // A team member on foot that portraits.xml does not name looks like the plain person.
    CHECK(c.seat_images("doc_single.e4p")[0] == c.seat_images("doc.e4p")[0]);
}

TEST_CASE("ui: a portrait's name is found with and without its id prefix") {
    model::StringTable t;
    t.entries = {{"ID_PORTRAIT_DLK_1", "Turntable ladder"}, {"ID_FULL", "Full id"}, {"ID_NAME_ELW", "Command car"}};
    CHECK(model::portrait_name(t, {"DLK_1_1", "", "DLK_1"}) == "Turntable ladder");
    CHECK(model::portrait_name(t, {"DLK_1_1", "", "ID_FULL"}) == "Full id");
    CHECK(model::portrait_name(t, {"ELW", "", "UNKNOWN"}) == "Command car");
    CHECK(model::portrait_name(t, {"X", "", "As written"}) == "As written");
    CHECK(model::portrait_name(t, {}).empty());
}

TEST_CASE("ui: credits decode headings and retain incomplete markup") {
    CHECK(read_credits(bytes_of("\xc2\xa7(3)Studio\r\n\xc2\xa7(")) == "Studio\n\xc2\xa7(");
}

TEST_CASE("units: campaign dispatch selects exact mission indices and supports freeplay-only additions") {
    const std::string first = "Units/Vehicles/Police/01Car/unit.xml";
    const std::string second = "Units/Personnel/Police/02Officer/unit.xml";
    const auto read = files({
        {"mod:" + first, R"(<unit id="CAR">
          <campaign>
            <missions value="11 20"><prototype name="large"/><price value="340"/></missions>
            <missions value=" 1  3 "><prototype name="small"/><price value="215"/></missions>
          </campaign>
          <freeplay><missions><prototype name="standard"/></missions></freeplay>
        </unit>)"},
        {"mod:" + second, R"(<unit id="OFFICER"><freeplay><missions>
          <prototype name="officer"/></missions></freeplay></unit>)"},
    });
    const auto catalog = [&](int mission) { return load_unit_catalog({first, second}, read, nullptr, mission); };
    const auto early = catalog(1);
    REQUIRE(early.find("CAR"));
    CHECK(early.find("CAR")->price == 215);
    CHECK(early.find("CAR")->prototype == "small");
    CHECK(early.find("OFFICER"));
    const auto late = catalog(20);
    REQUIRE(late.find("CAR"));
    CHECK(late.find("CAR")->price == 340);
    const auto other = catalog(2);
    CHECK_FALSE(other.find("CAR"));
    CHECK(other.find("OFFICER"));
    const auto freeplay = catalog(0);
    REQUIRE(freeplay.find("CAR"));
    CHECK(freeplay.find("CAR")->prototype == "standard");
}

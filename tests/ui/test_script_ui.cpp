// The interface scripts make, laid out and clicked (oe/ui/script_ui.hpp).
#include "oe/codec/legacy/ui.hpp"
#include "oe/model/key_binding.hpp"
#include "oe/ui/hud.hpp"
#include "oe/ui/script_ui.hpp"

#include <doctest/doctest.h>

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace {

using namespace oe;
using render::UiRect;

// No pictures; a font of 6 x 12 glyphs (drawn 6 wide at scale 1, no extra spacing added by it).
class TestResources final : public ui::UiResources {
  public:
    TestResources() {
        model::BitmapFont font;
        for (char32_t c = 32; c < 127; ++c) {
            font.glyphs.push_back({c, 0, 0, 12, 12, 0});
        }
        font_ = std::make_unique<render::UiFont>(std::move(font), 1, 64, 64);
    }
    const ui::UiImage* image(const std::string&) override { return nullptr; }
    const render::UiFont* font(const std::string&) override { return font_.get(); }
    const model::StringTable& strings() override { return strings_; }
    model::StringTable strings_;

  private:
    std::unique_ptr<render::UiFont> font_;
};

model::Widget widget(std::uint32_t id, std::uint32_t parent, model::WidgetKind kind, const std::string& text = {}) {
    model::Widget w;
    w.id = id;
    w.parent = parent;
    w.kind = kind;
    w.text = text;
    return w;
}

std::shared_ptr<const model::ScriptUiView> view(std::vector<model::Widget> widgets) {
    auto v = std::make_shared<model::ScriptUiView>();
    v->widgets = std::move(widgets);
    return v;
}

ui::HudInput at(float x, float y) {
    ui::HudInput in;
    in.mouse_x = x;
    in.mouse_y = y;
    return in;
}

std::vector<ui::ScriptUiEvent> click(ui::ScriptUi& ui, const std::shared_ptr<const model::ScriptUiView>& v,
                                     const UiRect& r, float scale) {
    std::vector<ui::ScriptUiEvent> out;
    ui::HudInput in = at((r.x0 + r.x1) / 2, (r.y0 + r.y1) / 2);
    in.left_pressed = in.left_down = true;
    ui.update(v, in, 0, 1024 * scale, 768 * scale, scale, out);
    in.left_pressed = in.left_down = false;
    in.left_released = true;
    ui.update(v, in, 0, 1024 * scale, 768 * scale, scale, out);
    return out;
}

} // namespace

TEST_CASE("script ui: anchors, stacking, rows and columns") {
    TestResources res;
    ui::ScriptUi ui(res);
    auto a = widget(1, 0, model::WidgetKind::Panel);
    auto b = widget(2, 0, model::WidgetKind::Panel);
    auto corner = widget(3, 0, model::WidgetKind::Panel);
    corner.anchor = model::UiAnchor::BottomRight;
    corner.width = 100;
    corner.height = 50;
    auto moved = widget(4, 0, model::WidgetKind::Panel);
    moved.anchor = model::UiAnchor::BottomRight;
    moved.x = 100;
    moved.y = 20;
    moved.width = 100;
    moved.height = 50;
    const auto row = widget(5, 1, model::WidgetKind::Row);
    auto first = widget(6, 5, model::WidgetKind::Button, "Go");
    auto second = widget(7, 5, model::WidgetKind::Button, "Stop");
    auto hidden = widget(8, 1, model::WidgetKind::Label, "no");
    hidden.visible = false;
    auto under = widget(9, 8, model::WidgetKind::Label, "no");
    auto label = widget(10, 2, model::WidgetKind::Label, "Two");
    const auto v = view({a, b, corner, moved, row, first, second, hidden, under, label});
    std::vector<ui::ScriptUiEvent> out;
    ui.update(v, at(-1, -1), 0, 1024, 768, 1, out);

    CHECK(ui.rect(1).x0 == 8);
    CHECK(ui.rect(1).y0 == 8);
    CHECK(ui.rect(2).y0 > ui.rect(1).y1); // stacked below the first
    CHECK(ui.rect(3).x1 == 1016);
    CHECK(ui.rect(3).y1 == 760);
    CHECK(ui.rect(4).x1 == 916); // offset toward the middle
    CHECK(ui.rect(4).y1 == 740);
    CHECK(ui.rect(7).x0 > ui.rect(6).x1); // side by side
    CHECK(ui.rect(7).y0 == ui.rect(6).y0);
    CHECK(ui.rect(8).empty());
    CHECK(ui.rect(9).empty());

    render::UiDrawList list;
    ui.draw(list);
    CHECK_FALSE(list.empty());

    // Twice the window, twice the layout.
    ui.update(v, at(-1, -1), 0, 2048, 1536, 2, out);
    CHECK(ui.rect(1).x0 == 16);
    CHECK(ui.rect(3).x1 == 2032);
}

TEST_CASE("script ui: clicks, ticks, rows, disabled elements and tooltips") {
    TestResources res;
    res.strings_.entries["ID_GO"] = "Send now";
    ui::ScriptUi ui(res);
    auto panel = widget(1, 0, model::WidgetKind::Panel, "Station");
    auto button = widget(2, 1, model::WidgetKind::Button, "ID_GO");
    button.tooltip = "Send the unit";
    auto check = widget(3, 1, model::WidgetKind::Checkbox, "Sirens");
    check.checked = true;
    auto list = widget(4, 1, model::WidgetKind::List);
    list.rows = 2;
    for (int i = 0; i < 5; ++i) {
        list.items.push_back({"row " + std::to_string(i), i == 1 ? "the second" : "", i});
    }
    auto off = widget(5, 1, model::WidgetKind::Button, "Off");
    off.enabled = false;
    auto bar = widget(6, 1, model::WidgetKind::Progress);
    bar.value = 0.5f;
    auto image = widget(7, 1, model::WidgetKind::Image);
    image.icon = "UI/nothing.dds";
    auto v = view({panel, button, check, list, off, bar, image});
    std::vector<ui::ScriptUiEvent> out;
    ui.update(v, at(-1, -1), 0, 1024, 768, 1, out);
    CHECK_FALSE(ui.captures_mouse());
    CHECK(ui.rect(2).width() >= 8 * 12 + 20 - 1 - 8 * 6); // as wide as the translated text

    CHECK(click(ui, v, ui.rect(2), 1) == std::vector<ui::ScriptUiEvent>{{2, model::UiInputKind::Click, 0}});
    CHECK(ui.captures_mouse());
    CHECK(ui.tooltip() == "Send the unit");
    CHECK(click(ui, v, ui.rect(3), 1) == std::vector<ui::ScriptUiEvent>{{3, model::UiInputKind::Toggle, 0}});
    CHECK(click(ui, v, ui.rect(5), 1).empty()); // disabled
    CHECK(click(ui, v, ui.row_rect(4, 1), 1) ==
          std::vector<ui::ScriptUiEvent>{{4, model::UiInputKind::Select, 1}});
    CHECK(ui.tooltip() == "the second");
    CHECK(ui.row_rect(4, 3).empty()); // out of view

    // The wheel over the list scrolls it.
    const UiRect l = ui.rect(4);
    ui.update(v, at((l.x0 + l.x1) / 2, l.y0 + 4), -2, 1024, 768, 1, out);
    CHECK_FALSE(ui.row_rect(4, 3).empty());
    CHECK(ui.row_rect(4, 1).empty());

    // Press on one, release on another: nothing.
    out.clear();
    ui::HudInput in = at((ui.rect(2).x0 + ui.rect(2).x1) / 2, ui.rect(2).y0 + 2);
    in.left_pressed = in.left_down = true;
    ui.update(v, in, 0, 1024, 768, 1, out);
    in = at((ui.rect(3).x0 + ui.rect(3).x1) / 2, ui.rect(3).y0 + 2);
    in.left_released = true;
    ui.update(v, in, 0, 1024, 768, 1, out);
    CHECK(out.empty());

    // A selection a script made is scrolled into view.
    list.selected = 4;
    v = view({panel, button, check, list, off, bar, image});
    ui.update(v, at(-1, -1), 0, 1024, 768, 1, out);
    CHECK_FALSE(ui.row_rect(4, 4).empty());
}

TEST_CASE("script ui: nothing to show, and bad trees from the wire") {
    TestResources res;
    ui::ScriptUi ui(res);
    std::vector<ui::ScriptUiEvent> out;
    ui.update(nullptr, at(10, 10), 0, 1024, 768, 1, out);
    CHECK(ui.empty());
    CHECK_FALSE(ui.captures_mouse());
    // A child without its parent, a label with children and a label as a root are left out.
    const auto v = view({widget(2, 1, model::WidgetKind::Label), widget(3, 0, model::WidgetKind::Label),
                         widget(4, 0, model::WidgetKind::Panel), widget(5, 4, model::WidgetKind::Label, "seen"),
                         widget(6, 5, model::WidgetKind::Label)});
    ui.update(v, at(10, 10), 0, 1024, 768, 1, out);
    CHECK(ui.rect(2).empty());
    CHECK(ui.rect(3).empty());
    CHECK(ui.rect(6).empty());
    CHECK_FALSE(ui.rect(5).empty());
    render::UiDrawList list;
    ui.draw(list);
}

TEST_CASE("script ui: strips above the HUD, full-screen menus and labels in the world") {
    TestResources res;
    ui::ScriptUi ui(res);
    ui.set_hud_rects({100, 700, 500, 768}, {500, 700, 900, 768});
    auto strip = widget(1, 0, model::WidgetKind::Panel);
    strip.anchor = model::UiAnchor::CommandBar;
    auto strip_info = widget(2, 0, model::WidgetKind::Panel);
    strip_info.anchor = model::UiAnchor::InfoBar;
    auto tab_a = widget(3, 1, model::WidgetKind::Button, "Station");
    auto tab_b = widget(4, 1, model::WidgetKind::Button, "Fleet");
    auto tab_c = widget(5, 2, model::WidgetKind::Button, "Orders");
    auto full = widget(6, 0, model::WidgetKind::Panel, "Management");
    full.anchor = model::UiAnchor::Fullscreen;
    full.visible = false;
    auto inner = widget(7, 6, model::WidgetKind::Button, "Buy");
    auto label = widget(8, 0, model::WidgetKind::WorldLabel, "Chief");
    label.at_x = 10;
    label.at_y = 20;
    auto clickable = widget(9, 0, model::WidgetKind::WorldLabel, "Fire");
    clickable.checked = true;
    clickable.at_x = 11;
    auto offscreen = widget(10, 0, model::WidgetKind::WorldLabel, "Far");
    offscreen.at_x = -9999;
    const auto closed = view({strip, strip_info, tab_a, tab_b, tab_c, full, inner, label, clickable, offscreen});
    ui.set_projector([](const model::Widget& w, float& x, float& y) {
        if (w.at_x < -1000) {
            return false;
        }
        x = 300 + w.at_x * 10;
        y = 300 + w.at_y;
        return true;
    });
    std::vector<ui::ScriptUiEvent> out;
    ui.update(closed, at(-1, -1), 0, 1024, 768, 1, out);

    // Strips sit above the part of the HUD they belong to, their tabs side by side.
    CHECK(ui.rect(3).y1 < 700);
    CHECK(ui.rect(4).x0 > ui.rect(3).x1);
    CHECK(ui.rect(3).x0 >= 100);
    CHECK(ui.rect(5).x0 >= 500);
    CHECK(ui.rect(5).y1 < 700);
    // A hidden full-screen menu takes nothing.
    CHECK(ui.rect(6).empty());
    CHECK_FALSE(ui.fullscreen_open());
    CHECK_FALSE(ui.captures_mouse());
    // A label stands on its point; one that is off screen is not placed or hit.
    CHECK(ui.rect(8).x0 < 400);
    CHECK(ui.rect(8).x1 > 400);
    CHECK(ui.rect(8).y1 == 320);
    ui.update(closed, at(400, 310), 0, 1024, 768, 1, out);
    CHECK_FALSE(ui.captures_mouse()); // a label without a callback lets the pointer through
    // A label with a callback is clicked.
    const UiRect hit = ui.rect(9);
    REQUIRE_FALSE(hit.empty());
    out = click(ui, closed, hit, 1);
    REQUIRE(out.size() == 1);
    CHECK(out[0].widget == 9);
    // A tab is clicked like any button.
    out = click(ui, closed, ui.rect(3), 1);
    REQUIRE(out.size() == 1);
    CHECK(out[0].widget == 3);

    // The menu covers the game: a click outside is nobody's, the X closes, Escape does the same.
    auto shown = full;
    shown.visible = true;
    const auto open = view({strip, tab_a, shown, inner, label});
    ui.update(open, at(5, 5), 0, 1024, 768, 1, out);
    CHECK(ui.fullscreen_open());
    CHECK(ui.captures_mouse());
    out.clear();
    {
        ui::HudInput in = at(5, 5);
        in.left_pressed = in.left_down = true;
        ui.update(open, in, 0, 1024, 768, 1, out);
        in.left_pressed = in.left_down = false;
        in.left_released = true;
        ui.update(open, in, 0, 1024, 768, 1, out);
    }
    CHECK(out.empty());
    const UiRect menu = ui.rect(6);
    CHECK(menu.width() > 500);
    out = click(ui, open, {menu.x1 - 20, menu.y0 + 4, menu.x1 - 4, menu.y0 + 22}, 1);
    REQUIRE(out.size() == 1);
    CHECK(out[0].widget == 6);
    const auto escape = ui.close_fullscreen();
    REQUIRE(escape);
    CHECK(escape->widget == 6);
    // The button inside works.
    out = click(ui, open, ui.rect(7), 1);
    REQUIRE(out.size() == 1);
    CHECK(out[0].widget == 7);

    render::UiDrawList list;
    ui.draw(list);
    CHECK_FALSE(list.empty());
}

TEST_CASE("script ui: font spacing cancels measured cell padding without negative overlap") {
    model::BitmapFont tight;
    tight.cell_padding = 4.0f; // e.g. 2 font pixels of padding at density 2 (not 6)
    for (char32_t c = 32; c < 127; ++c) {
        tight.glyphs.push_back({c, 0, 0, 12, 24, 0}); // 6 font pixels wide at density 2
    }
    const render::UiFont tight_font(std::move(tight), 1, 64, 64, 2.0f);
    CHECK(tight_font.natural_char_spacing(-6.0f) == doctest::Approx(-2.0f));

    model::BitmapFont legacy;
    for (char32_t c = 32; c < 127; ++c) {
        legacy.glyphs.push_back({c, 0, 0, 12, 12, 0});
    }
    const render::UiFont legacy_font(std::move(legacy), 1, 64, 64);
    CHECK(legacy_font.natural_char_spacing(-6.0f) == doctest::Approx(-6.0f));

    // A 2-glyph label with tight_font advances by (6 - 2) = 4 px per glyph (never negative).
    render::UiTextStyle style;
    style.font = &tight_font;
    style.char_spacing = tight_font.natural_char_spacing(-6.0f);
    CHECK(render::text_width("AB", style) == doctest::Approx(10.0f));
}

TEST_CASE("script ui: a dialog click sends the node index and the server controls its checked look") {
    TestResources res;
    ui::ScriptUi ui(res);
    ui.set_dialog_loader([](const std::string&) {
        model::UiDialog d;
        d.root.kind = model::UiKind::Dialog;
        model::UiElement toggle;
        toggle.id = "mode";
        toggle.kind = model::UiKind::ToggleButton;
        toggle.width = 100;
        toggle.height = 40;
        toggle.look.font = "test";
        model::UiLook checked;
        checked.text = "on";
        toggle.states[static_cast<std::size_t>(model::UiState::Checked)] = checked;
        d.root.children.push_back(toggle);
        return d;
    });
    auto w = widget(7, 0, model::WidgetKind::Dialog);
    w.icon = "setup";
    const auto initial = view({w});
    const auto clicks = click(ui, initial, {0, 0, 100, 40}, 1);
    REQUIRE(clicks.size() == 1);
    CHECK(clicks[0].widget == 7);
    CHECK(clicks[0].kind == model::UiInputKind::Click);
    CHECK(clicks[0].value == 1);
    render::UiDrawList list;
    ui.draw(list);
    CHECK(list.empty());
    std::vector<ui::ScriptUiEvent> out;
    w.items.push_back({"mode", "", model::kDialogChecked});
    ui.update(view({w}), at(-1, -1), 0, 1024, 768, 1, out);
    ui.draw(list);
    CHECK_FALSE(list.empty());
    list.clear();
    ui.update(initial, at(-1, -1), 0, 1024, 768, 1, out);
    ui.draw(list);
    CHECK(list.empty());
}

TEST_CASE("script ui: a dialog renders escaped line breaks in mission instructions") {
    TestResources res;
    ui::ScriptUi ui(res);
    ui.set_dialog_loader([](const std::string&) {
        model::UiDialog d;
        d.root.kind = model::UiKind::Dialog;
        model::UiElement label;
        label.id = "help";
        label.kind = model::UiKind::Text;
        label.width = 100;
        label.height = 80;
        label.look.font = "test";
        d.root.children.push_back(label);
        return d;
    });
    auto w = widget(1, 0, model::WidgetKind::Dialog);
    w.icon = "setup";
    w.items.push_back({"help", R"(A\nB)", model::kDialogHasText});
    std::vector<ui::ScriptUiEvent> out;
    ui.update(view({w}), at(-1, -1), 0, 1024, 768, 1, out);
    render::UiDrawList list;
    ui.draw(list);
    REQUIRE_FALSE(list.vertices.empty());
    const auto& first = list.vertices.front();
    const auto& second = list.vertices[list.vertices.size() / 2];
    CHECK(second.x == first.x);
    CHECK(second.y > first.y);
}

TEST_CASE("script ui: a dialog placed past the right or bottom edge is clamped onto the screen") {
    TestResources res;
    ui::ScriptUi ui(res);
    ui.set_dialog_loader([](const std::string&) {
        model::UiDialog d;
        d.root.kind = model::UiKind::Dialog;
        d.root.x = 625;
        d.root.y = 540;
        model::UiElement btn;
        btn.id = "ok";
        btn.kind = model::UiKind::Button;
        btn.x = 10;
        btn.y = 20;
        btn.width = 500;
        btn.height = 400;
        btn.look.font = "test";
        btn.look.text = "ok";
        d.root.children.push_back(btn);
        return d;
    });
    auto w = widget(9, 0, model::WidgetKind::Dialog);
    w.icon = "pager";
    // The 500x400 button at (625+10, 540+20) would overflow 1024x768; clamping puts its bottom-right at (1024, 768).
    const auto clicks = click(ui, view({w}), {1024 - 500, 768 - 400, 1024, 768}, 1);
    REQUIRE(clicks.size() == 1);
    CHECK(clicks[0].widget == 9);
    CHECK(clicks[0].value == 1);
}

TEST_CASE("script ui: dialog element ids match case-insensitively and off-screen elements do not clamp") {
    TestResources res;
    ui::ScriptUi ui(res);
    ui.set_dialog_loader([](const std::string&) {
        model::UiDialog d;
        d.root.kind = model::UiKind::Dialog;
        d.root.x = 20;
        d.root.y = 128;
        model::UiElement text;
        text.id = "dme_Kopf";
        text.kind = model::UiKind::Text;
        text.x = 53;
        text.y = 81;
        text.width = 150;
        text.height = 77;
        text.look.font = "test";
        d.root.children.push_back(text);
        model::UiElement meta;
        meta.id = "dme_text";
        meta.kind = model::UiKind::Text;
        meta.x = 53;
        meta.y = 2082;
        meta.width = 150;
        meta.height = 80;
        meta.look.font = "test";
        d.root.children.push_back(meta);
        return d;
    });
    auto w = widget(10, 0, model::WidgetKind::Dialog);
    w.icon = "pager";
    w.items.push_back({.text = "DME_Kopf", .tooltip = "EINSATZ", .user = model::kDialogHasText});
    std::vector<ui::ScriptUiEvent> out;
    ui.update(view({w}), at(-1, -1), 0, 1024, 768, 1, out);
    render::UiDrawList list;
    ui.draw(list);
    REQUIRE_FALSE(list.vertices.empty());
    CHECK(list.vertices.front().y >= 128.0f + 81.0f);
}

TEST_CASE("script ui: a bottom toolbar stays aligned when its box has trailing padding") {
    TestResources res;
    ui::ScriptUi ui(res);
    ui.set_dialog_loader([](const std::string&) {
        model::UiDialog d;
        d.root.kind = model::UiKind::Dialog;
        auto& box = d.root.children.emplace_back();
        box.kind = model::UiKind::Box;
        box.x = 20;
        box.y = 620;
        box.width = 120;
        box.height = 190;
        auto& button = box.children.emplace_back();
        button.kind = model::UiKind::Button;
        button.y = 110;
        button.width = 100;
        button.height = 30;
        return d;
    });
    auto w = widget(9, 0, model::WidgetKind::Dialog);
    w.icon = "toolbar";
    const auto v = view({w});
    const auto clicks = click(ui, v, {20, 730, 120, 760}, 1);
    REQUIRE(clicks.size() == 1);
    CHECK(clicks.front().value == 2);
    CHECK(click(ui, v, {20, 688, 120, 718}, 1).empty());
}

TEST_CASE("script ui: a text edit moves and deletes by whole characters") {
    using Kind = model::TextInputEvent::Kind;
    ui::TextEdit edit;
    edit.reset("a\xc4\x8d", 4, 64);
    edit.apply({Kind::Backspace});
    CHECK(edit.text() == "a");
    edit.apply({Kind::Text, "\xc5\x99\nz"}); // the line break is left out
    CHECK(edit.text() == "a\xc5\x99z");
    edit.apply({Kind::Text, "12"}); // room for one more
    CHECK(edit.text() == "a\xc5\x99z1");
    edit.apply({Kind::Home});
    edit.apply({Kind::Right});
    edit.apply({Kind::Delete});
    CHECK(edit.text() == "az1");
    CHECK(edit.caret() == 1);
    edit.apply({Kind::End});
    edit.apply({Kind::Left});
    CHECK(edit.caret() == 2);
}

TEST_CASE("script ui: a text field commits on Enter and on losing focus, Escape restores") {
    using Kind = model::TextInputEvent::Kind;
    TestResources res;
    ui::ScriptUi ui(res);
    auto field = widget(2, 1, model::WidgetKind::TextInput, "Old");
    field.max_length = 16;
    const auto v = view({widget(1, 0, model::WidgetKind::Panel, "P"), field});
    std::vector<ui::ScriptUiEvent> out;
    ui.update(v, at(0, 0), 0, 1024, 768, 1, out);
    const UiRect r = ui.rect(2);
    CHECK_FALSE(ui.text_focused());

    const auto send = [&](std::vector<model::TextInputEvent> events) {
        ui::HudInput in = at(0, 0);
        in.typed = events;
        ui.update(v, in, 0, 1024, 768, 1, out);
    };
    CHECK(click(ui, v, r, 1).empty());
    CHECK(ui.text_focused());
    send({{Kind::Text, "er"}, {Kind::Commit}});
    REQUIRE(out.size() == 1);
    CHECK(out[0] == ui::ScriptUiEvent{2, model::UiInputKind::Text, 0, "Older"});
    CHECK_FALSE(ui.text_focused());

    out.clear();
    click(ui, v, r, 1);
    send({{Kind::Text, "x"}, {Kind::Cancel}});
    CHECK(out.empty());
    CHECK_FALSE(ui.text_focused());

    click(ui, v, r, 1);
    send({{Kind::Backspace}});
    ui::HudInput away = at(900, 700);
    away.left_pressed = away.left_down = true;
    ui.update(v, away, 0, 1024, 768, 1, out);
    REQUIRE(out.size() == 1);
    CHECK(out[0].text == "Ol");
    CHECK_FALSE(ui.text_focused());
}

TEST_CASE("script ui: key names parse, print and are kept from the game's keys") {
    const auto chord = model::parse_key_chord("shift+CTRL+k");
    REQUIRE(chord);
    CHECK(model::key_chord_text(*chord) == "Ctrl+Shift+K");
    CHECK_FALSE(model::key_chord_reserved(*chord));
    CHECK(model::parse_key_chord("NP+"));
    CHECK(model::parse_key_chord("Ctrl+NP+"));
    CHECK_FALSE(model::parse_key_chord("Ctrl+"));
    CHECK_FALSE(model::parse_key_chord("Ctrl+Ctrl+K"));
    CHECK_FALSE(model::parse_key_chord("Hyper+K"));
    CHECK_FALSE(model::key_chord_reserved(*model::parse_key_chord("F9")));
    CHECK(model::key_chord_reserved(*model::parse_key_chord("F1")));
    CHECK(model::key_chord_reserved(*model::parse_key_chord("W")));
    CHECK(model::key_chord_reserved(*model::parse_key_chord("Ctrl+1")));
    CHECK(model::key_chord_reserved(*model::parse_key_chord("9"))); // nine unit groups
    CHECK(model::key_chord_reserved(*model::parse_key_chord("Ctrl+7")));
    CHECK_FALSE(model::key_chord_reserved(*model::parse_key_chord("0")));
}

TEST_CASE("script ui: a map marker sits on the minimap and names itself under the pointer") {
    TestResources res;
    const std::string xml = R"(<?xml version="1.0"?>
<dialog version="1" id="radar" x="774" width="250" height="205">
  <staticbitmap id="radar_map" x="10" y="10" width="200" height="180"/>
</dialog>)";
    Bytes bytes(xml.begin(), xml.end());
    auto dialog = codec::legacy::read_ui_dialog(bytes, {});
    REQUIRE(dialog.ok());
    ui::HudDialogs dialogs;
    dialogs.radar = std::move(*dialog);
    ui::Hud hud(std::move(dialogs), res, nullptr);
    ui::HudData data;
    data.world_x1 = 1000;
    data.world_y1 = 1000;
    data.markers.push_back({500, 500, "", "Base", 0});
    data.markers.push_back({2000, 500, "", "Outside", 0});
    hud.update({}, data, 1024, 768);
    const UiRect r = hud.marker_rect(0);
    CHECK_FALSE(r.empty());
    CHECK(hud.marker_rect(1).empty());
    CHECK(hud.marker_rect(2).empty());
}

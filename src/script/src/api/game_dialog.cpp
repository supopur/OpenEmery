// The legacy GameDialog class: a mod's own dialog files, shown to the players as a
// model::WidgetKind::Dialog of the script interface, so they replicate like OEUI's panels.
#include "api/bridge.hpp"

#include "host_hooks.hpp"
#include "legacy_api.hpp"
#include "oe/codec/dialog.hpp"
#include "oe/vfs/path.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace oe::legacy_api {
namespace {

// Editor dialogs use name/caption controls. Keep addresses stable for comparisons with
// SDialogEvent::sender. The script may delete its handle before the host resets.
struct EditorControl {
    int widget = 0;
    bool checked = false;
    std::string caption;
};

struct EditorDialog {
    int panel = 0;
    std::map<std::string, EditorControl> controls;
    std::deque<SDialogEvent> events;
};

auto& editor_dialogs() {
    static std::unordered_map<SDialog*, EditorDialog> values;
    return values;
}

EditorDialog* editor_dialog(SDialog* dialog) {
    auto it = editor_dialogs().find(dialog);
    return it == editor_dialogs().end() ? nullptr : &it->second;
}

struct Element {
    std::string id;
    model::UiKind kind;
    std::string text;
    bool pickable;
    int parent;
};

struct Dialog {
    std::uint32_t widget = 0;
    std::string id;                // of the dialog file, what OnClickedElement gets
    std::vector<Element> elements; // ids in document order, as the views count them
};

std::unordered_map<const GameDialog*, Dialog>& dialogs() {
    static std::unordered_map<const GameDialog*, Dialog> values;
    return values;
}

void collect(const model::UiElement& e, std::vector<Element>& out, int parent = -1) {
    const auto index = static_cast<int>(out.size());
    out.push_back({e.id, e.kind, e.look.text.value_or(""), e.pickable, parent});
    for (const model::UiElement& c : e.children) {
        collect(c, out, index);
    }
}

bool same_id(std::string_view a, std::string_view b) {
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), [](unsigned char x, unsigned char y) {
               return std::tolower(x) == std::tolower(y);
           });
}

const Element* find_element(const GameDialog* self, const char* id) {
    const auto found = dialogs().find(self);
    if (!id || found == dialogs().end()) return nullptr;
    for (const Element& e : found->second.elements) {
        if (same_id(e.id, id)) return &e;
    }
    return nullptr;
}

const model::WidgetItem* item_for(const GameDialog* self, std::string_view id) {
    const auto* s = bridge::simulation();
    const auto found = dialogs().find(self);
    if (!s || found == dialogs().end()) return nullptr;
    const auto* w = s->world().script_ui().find(found->second.widget);
    if (!w) return nullptr;
    for (const auto& item : w->widget.items) {
        if (same_id(item.text, id)) return &item;
    }
    return nullptr;
}

// Changes what scripts made of one element.
template <class F>
bool change(const GameDialog* self, const char* element, F&& f) {
    sim::Simulation* s = bridge::simulation();
    const auto found = dialogs().find(self);
    if (!s || found == dialogs().end()) {
        return false;
    }
    const sim::ScriptWidget* w = s->world().script_ui().find(found->second.widget);
    if (!w) {
        return false;
    }
    sim::cmd::SetWidgetItem c;
    c.widget = found->second.widget;
    c.op = model::WidgetItemOp::Add;
    const Element* matched = element && *element ? find_element(self, element) : nullptr;
    c.text = matched ? matched->id : (element ? element : "");
    const std::vector<model::WidgetItem>& items = w->widget.items;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (same_id(items[i].text, c.text)) {
            c.op = model::WidgetItemOp::Set;
            c.index = static_cast<std::int32_t>(i);
            c.tooltip = items[i].tooltip;
            c.user = items[i].user;
            break;
        }
    }
    const std::string tooltip = c.tooltip;
    const std::int32_t user = c.user;
    f(c.tooltip, c.user);
    if (c.tooltip == tooltip && c.user == user) {
        return true; // timers set the same values again and again
    }
    if (!c.user && c.tooltip.empty()) c.op = model::WidgetItemOp::Remove;
    if (c.op == model::WidgetItemOp::Add && items.size() >= model::kMaxDialogItems) return false;
    bridge::execute(std::move(c));
    return true;
}

} // namespace

SDialog* EditorScript::LoadDialog(const char* path, const char* title) {
    auto* sim = bridge::simulation();
    if (!path || editor_dialogs().size() >= 128) return nullptr;
    std::string file = path;
    if (const auto at = file.find(":/"); at != std::string::npos) file.erase(at + 1, 1);
    const auto parsed = codec::load_dialog(file, script::detail::read_game_file);
    if (!parsed) return nullptr;
    EditorDialog d;
    if (sim) d.panel = OEUI::Panel(static_cast<int>(model::UiAnchor::TopLeft), title ? title : "");
    if (sim && !d.panel) return nullptr;
    if (sim) OEUI::SetVisible(d.panel, false);
    for (const auto& [name, caption, kind] : parsed->controls) {
        if (d.controls.contains(name)) continue;
        if (!sim) {
            // The script survey constructs editor tools without a running game.
            d.controls.emplace(name, EditorControl{0, false, caption});
            continue;
        }
        const auto& ui = sim->world().script_ui();
        sim::cmd::CreateWidget c;
        c.script = script::detail::current_script();
        c.parent = static_cast<std::uint32_t>(d.panel);
        c.widget.kind = kind == codec::DialogControl::Kind::Checkbox ? model::WidgetKind::Checkbox
                        : kind == codec::DialogControl::Kind::Button ? model::WidgetKind::Button : model::WidgetKind::Label;
        if (c.widget.kind != model::WidgetKind::Label) c.callback = "OnClickedElement";
        c.widget.text = caption;
        const auto id = ui.next_id();
        bridge::execute(std::move(c));
        if (ui.find(id)) d.controls.emplace(name, EditorControl{static_cast<int>(id), false, caption});
    }
    auto handle = std::make_unique<SDialog>();
    editor_dialogs().emplace(handle.get(), std::move(d));
    return handle.release(); // reset_dialogs deletes only handles still registered
}

SDialog::~SDialog() {
    auto entry = editor_dialogs().extract(this);
    if (entry && entry.mapped().panel) OEUI::Destroy(entry.mapped().panel);
}

void SDialog::Show(bool on) {
    if (auto* d = editor_dialog(this); d && d->panel) OEUI::SetVisible(d->panel, on);
}

void* SDialog::GetControl(const char* name) {
    auto* d = editor_dialog(this);
    if (!d || !name) return nullptr;
    const auto it = d->controls.find(name);
    return it == d->controls.end() ? nullptr : &it->second;
}

const char* SDialog::GetCaption(const char* name) {
    auto* c = static_cast<EditorControl*>(GetControl(name));
    return c ? c->caption.c_str() : "";
}

void SDialog::CheckboxSetChecked(const char* name, bool checked) {
    if (auto* c = static_cast<EditorControl*>(GetControl(name))) {
        c->checked = checked;
        if (c->widget) OEUI::SetChecked(c->widget, checked);
    }
}

bool SDialog::CheckboxIsChecked(const char* name) {
    auto* c = static_cast<EditorControl*>(GetControl(name));
    return c && (c->widget ? OEUI::IsChecked(c->widget) : c->checked);
}

bool SDialog::GetEvent(SDialogEvent& event) {
    auto* d = editor_dialog(this);
    if (!d || d->events.empty()) return false;
    event = d->events.front();
    d->events.pop_front();
    return true;
}

GameDialog::GameDialog() {}
// The widget stays on screen; a later dialog at the same address must not inherit it.
GameDialog::~GameDialog() { dialogs().erase(this); }

bool GameDialog::Load(const char* path) {
    sim::Simulation* s = bridge::simulation();
    if (!s || !path) {
        return false;
    }
    std::string file = path;
    if (const std::size_t at = file.find(":/"); at != std::string::npos) {
        file.erase(at + 1, 1); // "mod:/Ui/..."
    }
    const auto parsed = codec::load_dialog(file, script::detail::read_game_file);
    if (!parsed) return false;

    const sim::ScriptUiTable& ui = s->world().script_ui();
    Dialog& d = dialogs()[this];
    const auto* previous = ui.find(d.widget);
    if (previous && previous->widget.icon == file) {
        // Keep the widget's stacking order but restore all defaults.
        sim::cmd::SetWidgetItem clear;
        clear.widget = d.widget;
        clear.op = model::WidgetItemOp::Clear;
        bridge::execute(std::move(clear));
    } else {
        sim::cmd::CreateWidget c;
        c.script = script::detail::current_script();
        c.callback = "OnClickedElement";
        c.widget.kind = model::WidgetKind::Dialog;
        c.widget.icon = file;
        const std::uint32_t id = ui.next_id();
        bridge::execute(std::move(c));
        if (!ui.find(id)) return false;
        if (d.widget) bridge::execute(sim::cmd::DestroyWidget{d.widget});
        d.widget = id;
    }
    d.id = parsed->dialog.root.id;
    d.elements.clear();
    collect(parsed->dialog.root, d.elements);
    return true;
}

void GameDialog::Show(bool on) {
    Show("", on);
}

void GameDialog::Show(const char* element, bool on) {
    change(this, element, [&](std::string&, std::int32_t& bits) {
        bits = on ? bits & ~model::kDialogHidden : bits | model::kDialogHidden;
    });
}

const char* GameDialog::StaticText_GetText(const char* element) {
    if (!element) return "";
    const auto* item = item_for(this, element);
    if (item && (item->user & model::kDialogHasText)) return bridge::intern_name(item->tooltip);
    const auto* e = find_element(this, element);
    return e ? bridge::intern_name(e->text) : "";
}

bool GameDialog::Togglebutton_GetValue(const char* element) {
    const auto* item = element ? item_for(this, element) : nullptr;
    return item && (item->user & model::kDialogChecked);
}

bool GameDialog::Togglebutton_SetValue(const char* element, bool on) {
    const auto* e = find_element(this, element);
    if (!e || e->kind != model::UiKind::ToggleButton) return false;
    return change(this, element, [on](std::string&, std::int32_t& bits) {
        bits = on ? bits | model::kDialogChecked : bits & ~model::kDialogChecked;
    });
}

bool GameDialog::StaticText_SetText(const char* element, const char* text) {
    return change(this, element, [&](std::string& value, std::int32_t& bits) {
        value = text ? text : "";
        bits |= model::kDialogHasText;
    });
}

} // namespace oe::legacy_api

namespace oe::script::detail {

bool run_dialog_click(const sim::WidgetInput& input) {
    for (auto& [handle, d] : legacy_api::editor_dialogs()) {
        for (auto& [name, control] : d.controls) {
            if (static_cast<std::uint32_t>(control.widget) != input.widget) continue;
            if (d.events.size() == 128) d.events.pop_front();
            d.events.push_back({legacy_api::SDE_CLICKED, &control});
            return true;
        }
    }
    using oe::legacy_api::dialogs;
    for (const auto& [self, d] : dialogs()) {
        if (d.widget != input.widget) {
            continue;
        }
        if (input.value < 0 || static_cast<std::size_t>(input.value) >= d.elements.size()) {
            return true;
        }
        const auto& clicked = d.elements[static_cast<std::size_t>(input.value)];
        const bool toggle = clicked.kind == model::UiKind::ToggleButton;
        if (!clicked.pickable || (!toggle && clicked.kind != model::UiKind::Button)) return true;
        // A click can arrive after a timer hid the control or its parent.
        for (int i = input.value; i >= 0; i = d.elements[static_cast<std::size_t>(i)].parent) {
            const auto* item = legacy_api::item_for(self, i == 0 ? "" : d.elements[static_cast<std::size_t>(i)].id);
            if (item && (item->user & model::kDialogHidden)) return true;
        }
        // OnClickedElement reads the new value and may immediately change other buttons.
        if (toggle && !legacy_api::change(self, clicked.id.c_str(), [](std::string&, std::int32_t& bits) {
                bits ^= model::kDialogChecked;
            })) return true;
        // Copies: the script may load dialogs while it runs.
        std::string dialog = d.id;
        const std::string element = clicked.id;
        sim::Simulation* s = bridge_simulation();
        // Some missions handle a button under a different dialog ID. Only change
        // the callback argument, after validating and updating the actual control.
        const auto& lists = s->compat_rules().lists;
        if (const auto it = lists.find("dialog_click_" + dialog); it != lists.end()) {
            const auto& rule = it->second;
            if (rule.size() >= 3 && legacy_api::same_id(rule[0], vfs::parse(s->map_asset()).path) &&
                std::find(rule.begin() + 2, rule.end(), element) != rule.end()) {
                dialog = rule[1];
            }
        }
        const sim::PlayerId before = s->script_player();
        s->set_script_player(input.player);
        for (const auto& [sid, object] : mission_objects()) {
            if (script_has_method(sid, object, "OnClickedElement")) {
                const Value args[] = {dialog, element};
                (void)call_method(sid, object, "OnClickedElement", args);
            }
        }
        s->set_script_player(before);
        return true;
    }
    return false;
}

void reset_dialogs() {
    auto& handles = oe::legacy_api::editor_dialogs();
    while (!handles.empty()) delete handles.begin()->first; // destructor unregisters it
    oe::legacy_api::dialogs().clear();
}

} // namespace oe::script::detail

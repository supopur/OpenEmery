// The legacy GameDialog class: a mod's own dialog files, shown to the players as a
// model::WidgetKind::Dialog of the script interface, so they replicate like OEUI's panels.
#include "api/bridge.hpp"

#include "host_hooks.hpp"
#include "legacy_api.hpp"
#include "oe/codec/legacy/ui.hpp"

#include <algorithm>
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
// SDialogEvent::sender. Script pointers live until the host resets the dialog registry.
struct EditorControl {
    int widget = 0;
    bool checked = false;
    std::string caption;
};

struct EditorDialog final : SDialog {
    int panel = 0;
    std::map<std::string, EditorControl> controls;
    std::deque<SDialogEvent> events;
};

auto& editor_dialogs() {
    static std::unordered_map<SDialog*, std::unique_ptr<EditorDialog>> values;
    return values;
}

EditorDialog* editor_dialog(SDialog* dialog) {
    auto it = editor_dialogs().find(dialog);
    return it == editor_dialogs().end() ? nullptr : it->second.get();
}

struct Dialog {
    std::uint32_t widget = 0;
    std::string id;                    // of the dialog file, what OnClickedElement gets
    std::vector<std::string> elements; // ids in document order, as the views count them
};

std::unordered_map<const GameDialog*, Dialog>& dialogs() {
    static std::unordered_map<const GameDialog*, Dialog> values;
    return values;
}

void collect(const model::UiElement& e, std::vector<std::string>& out) {
    out.push_back(e.id);
    for (const model::UiElement& c : e.children) {
        collect(c, out);
    }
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
    c.text = element ? element : "";
    const std::vector<model::WidgetItem>& items = w->widget.items;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (items[i].text == c.text) {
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
    if (c.op == model::WidgetItemOp::Set && c.tooltip == tooltip && c.user == user) {
        return true; // timers set the same values again and again
    }
    bridge::execute(std::move(c));
    return true;
}

} // namespace

SDialog* EditorScript::LoadDialog(const char* path, const char* title) {
    auto* sim = bridge::simulation();
    if (!path || editor_dialogs().size() >= 128) return nullptr;
    std::string file = path;
    if (const auto at = file.find(":/"); at != std::string::npos) file.erase(at + 1, 1);
    const auto bytes = script::detail::read_game_file(file);
    if (!bytes) return nullptr;
    const auto parsed = codec::legacy::read_ui_dialog(*bytes, [](std::string_view p) {
        return script::detail::read_game_file(p);
    });
    if (!parsed) return nullptr;
    auto d = std::make_unique<EditorDialog>();
    if (sim) d->panel = OEUI::Panel(static_cast<int>(model::UiAnchor::TopLeft), title ? title : "");
    if (sim && !d->panel) return nullptr;
    if (sim) OEUI::SetVisible(d->panel, false);
    for (const auto& e : parsed->root.children) {
        const auto* name = e.attribute("name");
        if (!name || name->empty() || d->controls.contains(*name)) continue;
        const auto* caption = e.attribute("caption");
        if (!sim) {
            // The script survey constructs editor tools without a running game.
            d->controls.emplace(*name, EditorControl{0, false, caption ? *caption : ""});
            continue;
        }
        const auto& ui = sim->world().script_ui();
        sim::cmd::CreateWidget c;
        c.script = script::detail::current_script();
        c.parent = static_cast<std::uint32_t>(d->panel);
        c.widget.kind = e.type == "checkbox" ? model::WidgetKind::Checkbox
                        : e.type == "button" ? model::WidgetKind::Button : model::WidgetKind::Label;
        if (c.widget.kind != model::WidgetKind::Label) c.callback = "OnClickedElement";
        if (caption) c.widget.text = *caption;
        const auto id = ui.next_id();
        bridge::execute(std::move(c));
        if (ui.find(id)) d->controls.emplace(*name, EditorControl{static_cast<int>(id), false, caption ? *caption : ""});
    }
    auto* handle = d.get();
    editor_dialogs().emplace(handle, std::move(d));
    return handle;
}

SDialog::~SDialog() = default;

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
GameDialog::~GameDialog() = default;

bool GameDialog::Load(const char* path) {
    sim::Simulation* s = bridge::simulation();
    if (!s || !path) {
        return false;
    }
    std::string file = path;
    if (const std::size_t at = file.find(":/"); at != std::string::npos) {
        file.erase(at + 1, 1); // "mod:/Ui/..."
    }
    const sim::ScriptUiTable& ui = s->world().script_ui();
    if (const auto found = dialogs().find(this); found != dialogs().end()) {
        const sim::ScriptWidget* w = ui.find(found->second.widget);
        if (w && w->widget.icon == file) {
            return true;
        }
    }
    const auto bytes = oe::script::detail::read_game_file(file);
    if (!bytes) {
        return false;
    }
    const codec::legacy::FileReader read = [](std::string_view p) { return oe::script::detail::read_game_file(p); };
    const auto parsed = codec::legacy::read_ui_dialog(*bytes, read);
    if (!parsed) {
        return false;
    }
    sim::cmd::CreateWidget c;
    c.script = oe::script::detail::current_script();
    c.callback = "OnClickedElement";
    c.widget.kind = model::WidgetKind::Dialog;
    c.widget.icon = file;
    const std::uint32_t id = ui.next_id();
    bridge::execute(std::move(c));
    if (!ui.find(id)) {
        return false;
    }
    Dialog& d = dialogs()[this];
    d = {id, parsed->root.id, {}};
    collect(parsed->root, d.elements);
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
        for (auto& [name, control] : d->controls) {
            if (static_cast<std::uint32_t>(control.widget) != input.widget) continue;
            if (d->events.size() == 128) d->events.pop_front();
            d->events.push_back({legacy_api::SDE_CLICKED, &control});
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
        // Copies: the script may load dialogs while it runs.
        const std::string dialog = d.id;
        const std::string element = d.elements[static_cast<std::size_t>(input.value)];
        sim::Simulation* s = bridge_simulation();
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
    oe::legacy_api::editor_dialogs().clear();
    oe::legacy_api::dialogs().clear();
}

} // namespace oe::script::detail

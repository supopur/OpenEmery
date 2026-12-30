// OpenEmery OEUI namespace (api/openemery/ui.json): interface elements scripts make
// (docs/modding/openemery-api.md, docs/sim.md "Script interface").
//
// The simulation keeps the elements; a player's click reaches it as cmd::UiInput, and
// run_ui_callback calls the element's callback ("Function" or "Object::Method" of the script
// that made it, void F(GameObject* owner, int element, int user)) as that player.
#include "api/bridge.hpp"
#include "api/supervisor.hpp"

#include "host_hooks.hpp"
#include "legacy_api.hpp"
#include "oe/model/interface.hpp"
#include "oe/model/text_input.hpp"
#include "oe/script/legacy_dispatch.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>

namespace oe::legacy_api {
namespace {

using Severity = oe::script::ScriptMessage::Severity;

constexpr std::size_t kMaxReported = 1024;

// Writes to the running script's messages, once for each text.
void report_once(const char* what, std::string_view detail = {}) {
    static const sim::Simulation* reported_for = nullptr;
    static std::unordered_set<std::string> reported;
    if (reported_for != bridge::simulation()) {
        reported_for = bridge::simulation();
        reported.clear();
    }
    if (reported.size() >= kMaxReported) {
        return;
    }
    std::string text = "OEUI: ";
    if (!detail.empty()) {
        text += "'";
        text += detail.substr(0, 128);
        text += "': ";
    }
    text += what;
    if (reported.insert(text).second) {
        oe::script::detail::script_output(Severity::Warning, std::move(text));
    }
}

std::string str(const char* s) {
    return s ? std::string(s) : std::string();
}

const sim::ScriptWidget* find(int element) {
    sim::Simulation* s = bridge::simulation();
    return s && element > 0 ? s->world().script_ui().find(static_cast<std::uint32_t>(element)) : nullptr;
}

const model::Widget* widget(int element) {
    const sim::ScriptWidget* w = find(element);
    return w ? &w->widget : nullptr;
}
const model::Widget* widget_of(int element) {
    return widget(element);
}

// The new element's id, or 0.
int create(model::Widget widget, int parent, const char* callback, int user, int player,
           const GameObject* owner, int toggles = 0) {
    sim::Simulation* s = bridge::simulation();
    if (!s) {
        return 0;
    }
    sim::ScriptWidget w;
    w.script = oe::script::detail::current_script();
    w.callback = str(callback);
    w.user = user;
    if (player < 0 || static_cast<std::uint32_t>(player) > sim::kMaxPlayerId) {
        report_once(sim::widget_status_text(sim::WidgetStatus::BadPlayer));
        return 0;
    }
    w.player = sim::PlayerId{static_cast<std::uint32_t>(player)};
    if (owner) {
        w.object = bridge::valid_ptr(owner) ? bridge::as_object(*owner) : sim::ObjectId{};
        if (!w.object || !s->world().exists(w.object)) {
            report_once(sim::widget_status_text(sim::WidgetStatus::NoObject));
            return 0;
        }
    }
    if (!w.callback.empty()) {
        if (const char* problem = oe::script::detail::callback_problem(w.script, w.callback)) {
            report_once(problem, w.callback);
            return 0;
        }
    }
    w.widget = std::move(widget);
    const std::uint32_t parent_id = parent > 0 ? static_cast<std::uint32_t>(parent) : 0;
    const bool root = w.widget.kind == model::WidgetKind::Panel || w.widget.kind == model::WidgetKind::WorldLabel ||
                      w.widget.kind == model::WidgetKind::MapMarker || w.widget.kind == model::WidgetKind::Document;
    if (!root && parent_id == 0) {
        report_once(sim::widget_status_text(sim::WidgetStatus::BadParent));
        return 0;
    }
    if (toggles != 0) {
        const model::Widget* t = widget_of(toggles);
        if (!t || t->kind != model::WidgetKind::Panel) {
            report_once("a tab needs a panel to show and hide");
            return 0;
        }
    }
    const sim::ScriptUiTable& ui = s->world().script_ui();
    if (const sim::WidgetStatus status = ui.check(w, parent_id); status != sim::WidgetStatus::Ok) {
        report_once(sim::widget_status_text(status), w.widget.text);
        return 0;
    }
    const std::uint32_t id = ui.next_id();
    sim::cmd::CreateWidget c;
    c.script = w.script;
    c.parent = parent_id;
    c.callback = w.callback;
    c.user = w.user;
    c.player = w.player;
    c.owner = w.object;
    c.widget = std::move(w.widget);
    c.toggles = static_cast<std::uint32_t>(toggles);
    bridge::execute(std::move(c));
    return ui.find(id) ? static_cast<int>(id) : 0;
}

model::Widget make(model::WidgetKind kind, const char* text = nullptr, const char* tooltip = nullptr) {
    model::Widget w;
    w.kind = kind;
    w.text = str(text);
    w.tooltip = str(tooltip);
    return w;
}

void set(int element, model::WidgetProperty property, int number = 0, float value = 0.0f,
         const char* text = nullptr) {
    if (find(element)) {
        bridge::execute(
            sim::cmd::SetWidget{static_cast<std::uint32_t>(element), property, number, value, str(text)});
    }
}

const model::Widget* list_of(int list) {
    const model::Widget* w = widget(list);
    if (w && w->kind != model::WidgetKind::List) {
        report_once("the element is not a list");
        return nullptr;
    }
    return w;
}

const model::WidgetItem* item_of(int list, int index) {
    const model::Widget* w = list_of(list);
    return w && index >= 0 && static_cast<std::size_t>(index) < w->items.size()
               ? &w->items[static_cast<std::size_t>(index)]
               : nullptr;
}

// A map marker on an object, or (no object) at a point.
int marker(model::Widget w, const char* icon, const char* tooltip, int player) {
    w.icon = str(icon);
    w.tooltip = str(tooltip);
    return create(std::move(w), 0, nullptr, 0, player, nullptr);
}

void item_op(int list, model::WidgetItemOp op, int index, const char* text = nullptr, int user = 0,
             const char* tooltip = nullptr) {
    bridge::execute(sim::cmd::SetWidgetItem{static_cast<std::uint32_t>(list), op, index, str(text),
                                            str(tooltip), user});
}

bool is_document(int element) {
    const model::Widget* w = widget(element);
    if (!w || w->kind != model::WidgetKind::Document) {
        report_once("the element is not a document");
        return false;
    }
    return true;
}

bool set_field(int document, const char* table, int row, model::UiField field) {
    if (!is_document(document)) {
        return false;
    }
    const std::string name = field.name;
    if (!model::is_ui_name(name) || (table && *table && !model::is_ui_name(table))) {
        report_once("a table or field name must be letters, digits and _, at most 32", name);
        return false;
    }
    if (field.text.size() > model::kMaxUiText || !std::isfinite(field.number)) {
        report_once("the value is too long or not a number", name);
        return false;
    }
    const auto id = static_cast<std::uint32_t>(document);
    const std::string where = str(table);
    bridge::execute(sim::cmd::SetUiField{id, where, row, std::move(field)});
    const model::UiRow* r = bridge::simulation()->world().script_ui().find_row(id, where, row);
    if (!r || std::none_of(r->fields.begin(), r->fields.end(), [&](const auto& f) { return f.name == name; })) {
        report_once("too many rows or fields in the document", name);
        return false;
    }
    return true;
}
model::UiField int_field(const char* name, int v) {
    return {str(name), model::UiValueType::Int, v, 0, {}};
}
model::UiField float_field(const char* name, float v) {
    return {str(name), model::UiValueType::Float, 0, v, {}};
}
model::UiField bool_field(const char* name, bool v) {
    return {str(name), model::UiValueType::Bool, v ? 1 : 0, 0, {}};
}
model::UiField text_field(const char* name, const char* v) {
    return {str(name), model::UiValueType::Text, 0, 0, str(v)};
}

// The action whose callback runs now, or null.
const sim::WidgetInput* action() {
    const sim::Simulation* s = bridge::simulation();
    const sim::WidgetInput* a = s ? s->world().script_ui().action() : nullptr;
    if (!a) {
        report_once("arguments and answers exist only in an action's callback");
    }
    return a;
}
const model::UiField* argument(const char* name) {
    const sim::WidgetInput* a = action();
    if (!a || !name) {
        return nullptr;
    }
    const auto it =
        std::find_if(a->arguments.begin(), a->arguments.end(), [&](const auto& f) { return f.name == name; });
    return it != a->arguments.end() ? &*it : nullptr;
}
void answer(bool ok, const char* text) {
    const sim::WidgetInput* a = action();
    if (!a) {
        return;
    }
    std::string said = str(text);
    if (said.size() > model::kMaxUiText) {
        report_once("the answer is too long");
        said.clear();
    }
    bridge::execute(sim::cmd::SendUiNote{a->widget, a->player, a->request, ok, {}, std::move(said), 0});
}

// The player of an interface part call: 0 or -1 is everybody.
bool parts_player(const char* what, int player, sim::PlayerId& out) {
    if (player < -1 || player > static_cast<int>(sim::kMaxPlayerId)) {
        report_once(sim::widget_status_text(sim::WidgetStatus::BadPlayer), what);
        return false;
    }
    out = sim::PlayerId{player < 0 ? 0u : static_cast<std::uint32_t>(player)};
    return true;
}

bool is_part(const char* what, int part) {
    if (part < 0 || part >= static_cast<int>(model::InterfacePart::Count)) {
        report_once("no such part of the interface", what);
        return false;
    }
    return true;
}

} // namespace

namespace OEUI {

int Document(const char* path, int player, GameObject* owner) {
    if (!path || !*path) {
        report_once("Document: no path");
        return 0;
    }
    model::Widget w = make(model::WidgetKind::Document);
    w.icon = path;
    return create(std::move(w), 0, nullptr, 0, player, owner);
}

bool SetInt(int document, const char* name, int value) {
    return set_field(document, nullptr, 0, int_field(name, value));
}
bool SetFloat(int document, const char* name, float value) {
    return set_field(document, nullptr, 0, float_field(name, value));
}
bool SetBool(int document, const char* name, bool value) {
    return set_field(document, nullptr, 0, bool_field(name, value));
}
bool SetString(int document, const char* name, const char* value) {
    return set_field(document, nullptr, 0, text_field(name, value));
}
bool SetRowInt(int document, const char* table, int row, const char* field, int value) {
    return set_field(document, table, row, int_field(field, value));
}
bool SetRowFloat(int document, const char* table, int row, const char* field, float value) {
    return set_field(document, table, row, float_field(field, value));
}
bool SetRowBool(int document, const char* table, int row, const char* field, bool value) {
    return set_field(document, table, row, bool_field(field, value));
}
bool SetRowString(int document, const char* table, int row, const char* field, const char* value) {
    return set_field(document, table, row, text_field(field, value));
}
void RemoveRow(int document, const char* table, int row) {
    if (is_document(document)) {
        bridge::execute(sim::cmd::RemoveUiRows{static_cast<std::uint32_t>(document), str(table), row, false});
    }
}
void ClearRows(int document, const char* table) {
    if (is_document(document)) {
        bridge::execute(sim::cmd::RemoveUiRows{static_cast<std::uint32_t>(document), str(table), 0, true});
    }
}

bool OnAction(int document, const char* action, const char* callback) {
    if (!is_document(document)) {
        return false;
    }
    if (!model::is_ui_name(str(action))) {
        report_once("OnAction: a name must be letters, digits and _, at most 32", str(action));
        return false;
    }
    if (callback && *callback) {
        const sim::ScriptWidget* w = find(document);
        if (const char* problem = oe::script::detail::callback_problem(w->script, callback)) {
            report_once(problem, callback);
            return false;
        }
    }
    bridge::execute(sim::cmd::SetUiAction{static_cast<std::uint32_t>(document), str(action), str(callback)});
    return true;
}

bool SendEvent(int document, const char* event, int value, const char* text, int player) {
    if (!is_document(document)) {
        return false;
    }
    if (!model::is_ui_name(str(event)) || str(text).size() > model::kMaxUiText || player < 0 ||
        static_cast<std::uint32_t>(player) > sim::kMaxPlayerId) {
        report_once("SendEvent: bad name, text or player", str(event));
        return false;
    }
    bridge::execute(sim::cmd::SendUiNote{static_cast<std::uint32_t>(document),
                                         sim::PlayerId{static_cast<std::uint32_t>(player)}, 0, true, str(event),
                                         str(text), value});
    return true;
}

bool HasArg(const char* name) {
    return argument(name) != nullptr;
}
// Numbers convert into each other; a text is never read as a number.
int ArgInt(const char* name, int fallback) {
    const model::UiField* f = argument(name);
    if (!f || f->type == model::UiValueType::Text) {
        return fallback;
    }
    return f->type == model::UiValueType::Float ? static_cast<int>(std::clamp(f->number, -2e9f, 2e9f)) : f->integer;
}
float ArgFloat(const char* name, float fallback) {
    const model::UiField* f = argument(name);
    if (!f || f->type == model::UiValueType::Text) {
        return fallback;
    }
    return f->type == model::UiValueType::Float ? f->number : static_cast<float>(f->integer);
}
bool ArgBool(const char* name, bool fallback) {
    const model::UiField* f = argument(name);
    return f && f->type == model::UiValueType::Bool ? f->integer != 0 : fallback;
}
const char* ArgString(const char* name, const char* fallback) {
    const model::UiField* f = argument(name);
    return f && f->type == model::UiValueType::Text ? bridge::intern_name(f->text) : bridge::intern_name(str(fallback));
}
void Accept(const char* text) {
    answer(true, text);
}
void Reject(const char* reason) {
    answer(false, reason);
}

int Panel(int anchor, const char* title, int player, GameObject* owner) {
    if (anchor < 0 || anchor >= model::kUiAnchorCount) {
        report_once("unknown anchor");
        return 0;
    }
    model::Widget w = make(model::WidgetKind::Panel, title);
    w.anchor = static_cast<model::UiAnchor>(anchor);
    return create(std::move(w), 0, nullptr, 0, player, owner);
}

int Row(int parent) {
    return create(make(model::WidgetKind::Row), parent, nullptr, 0, 0, nullptr);
}

int Column(int parent) {
    return create(make(model::WidgetKind::Column), parent, nullptr, 0, 0, nullptr);
}

int Label(int parent, const char* text, const char* tooltip) {
    return create(make(model::WidgetKind::Label, text, tooltip), parent, nullptr, 0, 0, nullptr);
}

int Button(int parent, const char* text, const char* callback, const char* tooltip, int user) {
    return create(make(model::WidgetKind::Button, text, tooltip), parent, callback, user, 0, nullptr);
}

int IconButton(int parent, const char* icon, const char* callback, const char* tooltip, int user) {
    model::Widget w = make(model::WidgetKind::Button, nullptr, tooltip);
    w.icon = str(icon);
    return create(std::move(w), parent, callback, user, 0, nullptr);
}

int List(int parent, const char* callback, int rows, int user) {
    model::Widget w = make(model::WidgetKind::List);
    w.rows = rows;
    return create(std::move(w), parent, callback, user, 0, nullptr);
}

int ProgressBar(int parent, float value, const char* tooltip) {
    model::Widget w = make(model::WidgetKind::Progress, nullptr, tooltip);
    w.value = value;
    return create(std::move(w), parent, nullptr, 0, 0, nullptr);
}

int Image(int parent, const char* path, const char* tooltip) {
    model::Widget w = make(model::WidgetKind::Image, nullptr, tooltip);
    w.icon = str(path);
    return create(std::move(w), parent, nullptr, 0, 0, nullptr);
}

int CheckBox(int parent, const char* text, bool checked, const char* callback, const char* tooltip, int user) {
    model::Widget w = make(model::WidgetKind::Checkbox, text, tooltip);
    w.checked = checked;
    return create(std::move(w), parent, callback, user, 0, nullptr);
}

int Tab(int parent, const char* text, int panel, const char* tooltip) {
    return create(make(model::WidgetKind::Button, text, tooltip), parent, nullptr, 0, 0, nullptr, panel);
}

int WorldLabel(GameObject* target, const char* text, const char* icon, int player, const char* callback,
               int user) {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id =
        s && target && bridge::valid_ptr(target) ? bridge::as_object(*target) : sim::ObjectId{};
    if (!id || !s->world().exists(id)) {
        report_once(sim::widget_status_text(sim::WidgetStatus::NoObject));
        return 0;
    }
    model::Widget w = make(model::WidgetKind::WorldLabel, text);
    w.icon = str(icon);
    w.target = id.value;
    return create(std::move(w), 0, callback, user, player, nullptr);
}

int WorldLabelAt(const Vector& position, const char* text, const char* icon, int player, const char* callback,
                 int user) {
    model::Widget w = make(model::WidgetKind::WorldLabel, text);
    w.icon = str(icon);
    const oe::Vec3 p = bridge::vec_from_legacy(position);
    w.at_x = p.x;
    w.at_y = p.y;
    w.at_z = p.z;
    return create(std::move(w), 0, callback, user, player, nullptr);
}

int TextInput(int parent, const char* text, const char* callback, int maxLength) {
    if (maxLength < 1 || maxLength > model::kMaxTextInputLength) {
        report_once("TextInput: the length must be 1 to 128");
        return 0;
    }
    model::Widget w = make(model::WidgetKind::TextInput, text);
    w.max_length = maxLength;
    if (!model::is_line_text(w.text, static_cast<std::size_t>(maxLength), model::kMaxWidgetText)) {
        report_once("TextInput: the text is too long or has control characters");
        return 0;
    }
    return create(std::move(w), parent, callback, 0, 0, nullptr);
}

int MapMarker(const Vector& position, const char* icon, const char* tooltip, int player) {
    model::Widget w = make(model::WidgetKind::MapMarker);
    const oe::Vec3 p = bridge::vec_from_legacy(position);
    w.at_x = p.x;
    w.at_y = p.y;
    w.at_z = p.z;
    if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
        report_once("MapMarker: not a position");
        return 0;
    }
    return marker(std::move(w), icon, tooltip, player);
}

int MapMarkerOn(GameObject* object, const char* icon, const char* tooltip, int player) {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id =
        s && object && bridge::valid_ptr(object) ? bridge::as_object(*object) : sim::ObjectId{};
    if (!id || !s->world().exists(id)) {
        report_once(sim::widget_status_text(sim::WidgetStatus::NoObject));
        return 0;
    }
    model::Widget w = make(model::WidgetKind::MapMarker);
    w.target = id.value;
    return marker(std::move(w), icon, tooltip, player);
}

bool SetColor(int element, float r, float g, float b) {
    const model::Widget* w = widget(element);
    if (!w || (w->kind != model::WidgetKind::Label && w->kind != model::WidgetKind::Progress &&
               w->kind != model::WidgetKind::MapMarker) ||
        !std::isfinite(r) || !std::isfinite(g) || !std::isfinite(b)) {
        return false;
    }
    const auto byte = [](float v) {
        return static_cast<std::uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
    };
    set(element, model::WidgetProperty::Color,
        static_cast<int>(byte(r) | (byte(g) << 8) | (byte(b) << 16) | 0xff000000u));
    return true;
}

Vector GetColor(int element) {
    const model::Widget* w = widget(element);
    const std::uint32_t c = w ? w->color : 0;
    return bridge::vec_to_legacy({static_cast<float>(c & 0xff) / 255.0f, static_cast<float>((c >> 8) & 0xff) / 255.0f,
                                  static_cast<float>((c >> 16) & 0xff) / 255.0f});
}

bool SetPosition(int element, const Vector& position) {
    const model::Widget* w = widget(element);
    const oe::Vec3 p = bridge::vec_from_legacy(position);
    if (!w || w->kind != model::WidgetKind::MapMarker || w->target != 0 || !std::isfinite(p.x) ||
        !std::isfinite(p.y) || !std::isfinite(p.z)) {
        return false;
    }
    set(element, model::WidgetProperty::PositionX, 0, p.x);
    set(element, model::WidgetProperty::PositionY, 0, p.y);
    set(element, model::WidgetProperty::PositionZ, 0, p.z);
    return true;
}

Vector GetPosition(int element) {
    const model::Widget* w = widget(element);
    if (!w || (w->kind != model::WidgetKind::MapMarker && w->kind != model::WidgetKind::WorldLabel)) {
        return bridge::vec_to_legacy({});
    }
    oe::Vec3 at{w->at_x, w->at_y, w->at_z};
    if (w->kind == model::WidgetKind::MapMarker && w->target != 0) { // where its object is now
        const sim::Simulation* s = bridge::simulation();
        const sim::ObjectId id{w->target};
        at = s && s->world().exists(id) ? s->world().position(s->world().slot(id)) : oe::Vec3{};
    }
    return bridge::vec_to_legacy(at);
}

void SetPause(int panel, bool pause) {
    const model::Widget* w = widget(panel);
    if (w && w->kind != model::WidgetKind::Panel) {
        report_once("only a panel can pause the game");
        return;
    }
    set(panel, model::WidgetProperty::Pause, pause ? 1 : 0);
}

void SetText(int element, const char* text) {
    set(element, model::WidgetProperty::Text, 0, 0, text);
}
void SetTooltip(int element, const char* text) {
    set(element, model::WidgetProperty::Tooltip, 0, 0, text);
}
void SetIcon(int element, const char* icon) {
    set(element, model::WidgetProperty::Icon, 0, 0, icon);
}
void SetValue(int element, float value) {
    set(element, model::WidgetProperty::Value, 0, value);
}
void SetChecked(int element, bool checked) {
    set(element, model::WidgetProperty::Checked, checked ? 1 : 0);
}
void SetEnabled(int element, bool enabled) {
    set(element, model::WidgetProperty::Enabled, enabled ? 1 : 0);
}
void SetVisible(int element, bool visible) {
    set(element, model::WidgetProperty::Visible, visible ? 1 : 0);
}
void SetOffset(int element, int x, int y) {
    set(element, model::WidgetProperty::OffsetX, x);
    set(element, model::WidgetProperty::OffsetY, y);
}
void SetSize(int element, int width, int height) {
    set(element, model::WidgetProperty::Width, width);
    set(element, model::WidgetProperty::Height, height);
}

int AddItem(int list, const char* text, int user, const char* tooltip) {
    const model::Widget* w = list_of(list);
    if (!w) {
        return -1;
    }
    if (w->items.size() >= model::kMaxListItems) {
        report_once("too many rows in a list");
        return -1;
    }
    const std::size_t index = w->items.size();
    item_op(list, model::WidgetItemOp::Add, 0, text, user, tooltip);
    return static_cast<int>(index);
}
void SetItem(int list, int index, const char* text) {
    if (item_of(list, index)) {
        item_op(list, model::WidgetItemOp::Set, index, text);
    }
}
void RemoveItem(int list, int index) {
    if (item_of(list, index)) {
        item_op(list, model::WidgetItemOp::Remove, index);
    }
}
void ClearItems(int list) {
    if (const model::Widget* w = list_of(list); w && !w->items.empty()) {
        item_op(list, model::WidgetItemOp::Clear, 0);
    }
}
int ItemCount(int list) {
    const model::Widget* w = list_of(list);
    return w ? static_cast<int>(w->items.size()) : 0;
}
void Select(int list, int index) {
    if (list_of(list)) {
        set(list, model::WidgetProperty::Selected, index);
    }
}
int GetSelected(int list) {
    const model::Widget* w = list_of(list);
    return w ? w->selected : -1;
}
int GetItemUser(int list, int index) {
    const model::WidgetItem* i = item_of(list, index);
    return i ? i->user : 0;
}
const char* GetItemText(int list, int index) {
    const model::WidgetItem* i = item_of(list, index);
    return i ? bridge::intern_name(i->text) : "";
}

bool Exists(int element) {
    return find(element) != nullptr;
}
const char* GetText(int element) {
    const model::Widget* w = widget(element);
    return w ? bridge::intern_name(w->text) : "";
}
bool IsChecked(int element) {
    const model::Widget* w = widget(element);
    return w && w->checked;
}
float GetValue(int element) {
    const model::Widget* w = widget(element);
    return w ? w->value : 0.0f;
}

// The element's own settings: a hidden or disabled parent does not show here.
bool IsVisible(int element) {
    const model::Widget* w = widget(element);
    return w && w->visible;
}
bool IsEnabled(int element) {
    const model::Widget* w = widget(element);
    return w && w->enabled;
}

void Destroy(int element) {
    if (find(element)) {
        bridge::execute(sim::cmd::DestroyWidget{static_cast<std::uint32_t>(element), 0});
    }
}
void DestroyAll() {
    const std::uint32_t script = oe::script::detail::current_script();
    if (script != 0) {
        bridge::execute(sim::cmd::DestroyWidget{0, script});
    }
}

int GetPlayer() {
    const sim::Simulation* s = bridge::simulation();
    return s ? static_cast<int>(s->script_player().value) : 0;
}

void ShowPart(int part, bool shown, int player) {
    sim::cmd::SetInterface c;
    if (is_part("ShowPart", part) && parts_player("ShowPart", player, c.player)) {
        c.part = part;
        c.shown = shown;
        bridge::execute(std::move(c));
    }
}
bool IsPartShown(int part, int player) {
    const sim::Simulation* s = bridge::simulation();
    sim::PlayerId of;
    if (!s || !is_part("IsPartShown", part) || !parts_player("IsPartShown", player, of)) {
        return false;
    }
    const model::InterfaceParts parts = s->world().script_ui().parts(of).value_or(s->default_interface_parts());
    return parts.shown(static_cast<model::InterfacePart>(part));
}
void SetGroupCount(int count, int player) {
    sim::cmd::SetInterface c;
    if (parts_player("SetGroupCount", player, c.player)) {
        c.groups = std::clamp(count, 0, model::kMaxUnitGroups);
        bridge::execute(std::move(c));
    }
}
void ResetParts(int player) {
    sim::cmd::SetInterface c;
    if (parts_player("ResetParts", player, c.player)) {
        c.reset = true;
        bridge::execute(std::move(c));
    }
}

// Plays a clip or shows a picture in every player's supervisor window, behind the clip that plays
// (docs/modding/openemery-api.md "Supervisor window"). `seconds`: how long a picture stays (negative: the
// default); a video plays to its end.
void ShowSupervisor(const char* clip, float seconds) {
    if (!clip || !*clip) {
        report_once("ShowSupervisor: no clip");
        return;
    }
    play_supervisor(clip, seconds);
}

} // namespace OEUI

namespace OEInput {

bool Bind(const char* action, const char* key, const char* label, const char* callback) {
    sim::Simulation* s = bridge::simulation();
    if (!s) {
        return false;
    }
    sim::cmd::BindKey c{oe::script::detail::current_script(), str(action), str(key), str(label), str(callback)};
    const sim::KeyBindStatus status =
        s->world().script_ui().check_binding(c.action, c.key, c.label, c.callback);
    if (status != sim::KeyBindStatus::Ok) {
        report_once(sim::key_bind_status_text(status), c.key);
        return false;
    }
    if (!c.callback.empty()) {
        if (const char* problem = oe::script::detail::callback_problem(c.script, c.callback)) {
            report_once(problem, c.callback);
            return false;
        }
    }
    bridge::execute(std::move(c));
    return true;
}

bool Unbind(const char* action) {
    sim::Simulation* s = bridge::simulation();
    if (!s || !s->world().script_ui().find_key(str(action))) {
        return false;
    }
    bridge::execute(sim::cmd::UnbindKey{str(action)});
    return true;
}

bool IsBound(const char* action) {
    const sim::Simulation* s = bridge::simulation();
    return s && s->world().script_ui().find_key(str(action)) != nullptr;
}

const char* GetKey(const char* action) {
    const sim::Simulation* s = bridge::simulation();
    const sim::ScriptKeyBinding* k = s ? s->world().script_ui().find_key(str(action)) : nullptr;
    return k ? bridge::intern_name(k->shown.key) : "";
}

} // namespace OEInput
} // namespace oe::legacy_api

namespace oe::script::detail {

void run_ui_callback(const sim::WidgetInput& input) {
    sim::Simulation* s = bridge_simulation();
    if (!s) {
        return;
    }
    if (!input.action.empty()) { // a bound key (OEInput)
        if (!script_loaded(input.script)) {
            s->execute(sim::cmd::UnbindKey{input.action});
            return;
        }
        const Value args[] = {game_object_ref(sim::ObjectId{}), std::int64_t{0},
                              static_cast<std::int64_t>(input.player.value)};
        const sim::PlayerId before = s->script_player();
        s->set_script_player(input.player);
        const std::string_view name = input.callback;
        if (const std::size_t at = name.rfind("::"); at != std::string_view::npos) {
            (void)call_method(input.script, name.substr(0, at), name.substr(at + 2), args);
        } else {
            (void)call_function(input.script, name, args);
        }
        s->set_script_player(before);
        return;
    }
    if (run_dialog_click(input)) {
        return;
    }
    if (!script_loaded(input.script)) {
        s->execute(sim::cmd::DestroyWidget{0, input.script});
        return;
    }
    const Value args[] = {game_object_ref(input.object), std::int64_t{input.widget}, std::int64_t{input.user}};
    const sim::PlayerId before = s->script_player();
    s->set_script_player(input.player);
    const std::string_view name = input.callback;
    if (const std::size_t at = name.rfind("::"); at != std::string_view::npos) {
        (void)call_method(input.script, name.substr(0, at), name.substr(at + 2), args);
    } else {
        (void)call_function(input.script, name, args);
    }
    s->set_script_player(before);
}

} // namespace oe::script::detail

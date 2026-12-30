#include "oe/sim/script_ui.hpp"

#include "oe/model/text_input.hpp"
#include "oe/sim/simulation.hpp"

#include <algorithm>
#include <cmath>
#include <type_traits>
#include <utility>
#include <variant>

namespace oe::sim {

namespace {

bool is_container(model::WidgetKind k) {
    return k == model::WidgetKind::Panel || k == model::WidgetKind::Row || k == model::WidgetKind::Column;
}

// Cuts a text at its limit without splitting a UTF-8 code point.
std::string cut(const std::string& s, std::size_t max) {
    if (s.size() <= max) {
        return s;
    }
    std::size_t n = max;
    while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) {
        --n;
    }
    return s.substr(0, n);
}

} // namespace

const char* widget_status_text(WidgetStatus status) {
    switch (status) {
    case WidgetStatus::Ok: return "ok";
    case WidgetStatus::BadKind: return "unknown element";
    case WidgetStatus::BadParent: return "the parent is not a panel, row or column";
    case WidgetStatus::TooDeep: return "elements are nested too deep";
    case WidgetStatus::TooLong: return "a text, tooltip, path or callback name is too long";
    case WidgetStatus::NoObject: return "the owner is not an object";
    case WidgetStatus::BadPlayer: return "there is no such player";
    case WidgetStatus::TooMany: return "too many interface elements in the world";
    case WidgetStatus::TooManyOfPlayer: return "too many interface elements for this player";
    case WidgetStatus::TooManyPanels: return "too many panels for this player";
    }
    return "unknown";
}

WidgetStatus ScriptUiTable::check(const ScriptWidget& w, std::uint32_t parent) const {
    const model::Widget& v = w.widget;
    if (static_cast<std::uint8_t>(v.kind) >= model::kWidgetKindCount ||
        static_cast<std::uint8_t>(v.anchor) >= model::kUiAnchorCount) {
        return WidgetStatus::BadKind;
    }
    if (v.text.size() > model::kMaxWidgetText || v.tooltip.size() > model::kMaxWidgetTooltip ||
        v.icon.size() > model::kMaxWidgetPath || w.callback.size() > kMaxWidgetCallbackLength) {
        return WidgetStatus::TooLong;
    }
    PlayerId player = w.player;
    if (v.kind == model::WidgetKind::Panel || v.kind == model::WidgetKind::WorldLabel ||
        v.kind == model::WidgetKind::Dialog || v.kind == model::WidgetKind::MapMarker ||
        v.kind == model::WidgetKind::Document) {
        if (parent != 0) {
            return WidgetStatus::BadParent;
        }
        if (w.player.value > kMaxPlayerId) {
            return WidgetStatus::BadPlayer;
        }
        if (v.kind == model::WidgetKind::Panel) {
            if (const auto it = panels_.find(player.value);
                it != panels_.end() && it->second >= kMaxPanelsPerPlayer) {
                return WidgetStatus::TooManyPanels;
            }
        } else if (v.kind == model::WidgetKind::Document) {
            if (const auto it = document_count_.find(player.value);
                it != document_count_.end() && it->second >= kMaxDocumentsPerPlayer) {
                return WidgetStatus::TooManyPanels;
            }
        } else if ((v.kind == model::WidgetKind::WorldLabel || v.kind == model::WidgetKind::MapMarker) &&
                   (!std::isfinite(v.at_x) || !std::isfinite(v.at_y) || !std::isfinite(v.at_z))) {
            return WidgetStatus::BadKind;
        }
    } else {
        const ScriptWidget* p = find(parent);
        if (!p || !is_container(p->widget.kind)) {
            return WidgetStatus::BadParent;
        }
        player = p->player;
        std::size_t depth = 2;
        for (std::uint32_t at = p->widget.parent; at != 0; ++depth) {
            const ScriptWidget* up = find(at);
            at = up ? up->widget.parent : 0;
        }
        if (depth > model::kMaxWidgetDepth) {
            return WidgetStatus::TooDeep;
        }
    }
    if (widgets_.size() >= kMaxWidgets) {
        return WidgetStatus::TooMany;
    }
    if (size(player) >= kMaxWidgetsPerPlayer) {
        return WidgetStatus::TooManyOfPlayer;
    }
    return WidgetStatus::Ok;
}

std::uint32_t ScriptUiTable::add(ScriptWidget w, std::uint32_t parent) {
    const std::uint32_t id = next_id_++;
    w.widget.id = id;
    w.widget.parent = parent;
    if (const auto p = widgets_.find(parent); p != widgets_.end()) {
        w.player = p->second.player;
        w.object = p->second.object;
        p->second.children.push_back(id);
    } else if (w.widget.kind == model::WidgetKind::Panel) {
        ++panels_[w.player.value];
    } else if (w.widget.kind == model::WidgetKind::Document) {
        ++document_count_[w.player.value];
    }
    ++per_player_[w.player.value];
    widgets_.emplace(id, std::move(w));
    touch();
    return id;
}

void ScriptUiTable::erase_tree(std::uint32_t id) {
    const auto it = widgets_.find(id);
    if (it == widgets_.end()) {
        return;
    }
    const std::vector<std::uint32_t> children = std::move(it->second.children);
    for (const std::uint32_t c : children) {
        erase_tree(c);
    }
    const ScriptWidget& w = widgets_.at(id);
    touch();
    if (w.widget.parent == 0 && w.widget.kind == model::WidgetKind::Panel) {
        if (--panels_[w.player.value] == 0) {
            panels_.erase(w.player.value);
        }
    } else if (w.widget.kind == model::WidgetKind::Document) {
        if (--document_count_[w.player.value] == 0) {
            document_count_.erase(w.player.value);
        }
        forget_document(id);
    }
    if (--per_player_[w.player.value] == 0) {
        per_player_.erase(w.player.value);
    }
    widgets_.erase(id);
}

bool ScriptUiTable::destroy(std::uint32_t id) {
    const auto it = widgets_.find(id);
    if (it == widgets_.end()) {
        return false;
    }
    if (const auto p = widgets_.find(it->second.widget.parent); p != widgets_.end()) {
        std::erase(p->second.children, id);
    }
    erase_tree(id);
    return true;
}

std::size_t ScriptUiTable::destroy_script(std::uint32_t script) {
    std::vector<std::uint32_t> ids;
    for (const auto& [id, w] : widgets_) {
        if (w.script == script) {
            ids.push_back(id);
        }
    }
    const std::size_t before = widgets_.size();
    for (const std::uint32_t id : ids) {
        destroy(id); // one destroyed with its parent is gone already
    }
    return before - widgets_.size();
}

std::size_t ScriptUiTable::destroy_object(ObjectId object) {
    if (!object || widgets_.empty()) {
        return 0;
    }
    std::vector<std::uint32_t> ids;
    for (const auto& [id, w] : widgets_) {
        if (w.object == object && w.widget.parent == 0) {
            ids.push_back(id);
        }
    }
    const std::size_t before = widgets_.size();
    for (const std::uint32_t id : ids) {
        destroy(id);
    }
    return before - widgets_.size();
}

std::size_t ScriptUiTable::destroy_player(PlayerId player) {
    player_parts_.erase(player.value);
    if (player == kNoPlayer) {
        return 0;
    }
    presses_.erase(player.value);
    action_presses_.erase(player.value);
    std::vector<std::uint32_t> ids;
    for (const auto& [id, w] : widgets_) {
        if (w.player == player && w.widget.parent == 0) {
            ids.push_back(id);
        }
    }
    const std::size_t before = widgets_.size();
    for (const std::uint32_t id : ids) {
        destroy(id);
    }
    views_.erase(player.value);
    return before - widgets_.size();
}

const ScriptWidget* ScriptUiTable::find(std::uint32_t id) const {
    const auto it = widgets_.find(id);
    return it != widgets_.end() ? &it->second : nullptr;
}

std::size_t ScriptUiTable::size(PlayerId player) const {
    const auto it = per_player_.find(player.value);
    return it != per_player_.end() ? it->second : 0;
}

bool ScriptUiTable::usable(std::uint32_t id, PlayerId player) const {
    std::size_t depth = 0;
    for (const ScriptWidget* w = find(id); w != nullptr; w = find(w->widget.parent)) {
        if (!w->widget.visible || !w->widget.enabled ||
            (w->player != kNoPlayer && w->player != player) || ++depth > model::kMaxWidgetDepth) {
            return false;
        }
        if (w->widget.parent == 0) {
            return true;
        }
    }
    return false;
}

bool ScriptUiTable::input(std::uint32_t id, model::UiInputKind kind, std::int32_t value, PlayerId player,
                          WidgetInput& out, std::string_view typed) {
    const auto it = widgets_.find(id);
    if (it == widgets_.end() || !usable(id, player)) {
        return false;
    }
    ScriptWidget& w = it->second;
    model::Widget& v = w.widget;
    bool changed = false;
    bool touched = false; // the view changes without it being a pick or a tick
    std::string text = v.text;
    switch (kind) {
    case model::UiInputKind::Click:
        if (v.kind == model::WidgetKind::Dialog) {
            break; // `value` is the element's index in the dialog file
        }
        value = 0;
        if (v.kind == model::WidgetKind::Panel && v.anchor == model::UiAnchor::Fullscreen) {
            v.visible = false; // its X
            touched = true;
        } else if (v.kind == model::WidgetKind::WorldLabel && !w.callback.empty()) {
            // A label that has a callback is clickable.
        } else if (v.kind != model::WidgetKind::Button) {
            return false;
        } else if (w.toggles != 0) {
            // A tab: show or hide its panel.
            const auto target = widgets_.find(w.toggles);
            if (target != widgets_.end() && target->second.widget.kind == model::WidgetKind::Panel &&
                (target->second.player == kNoPlayer || target->second.player == player)) {
                target->second.widget.visible = !target->second.widget.visible;
                touched = true;
            }
        }
        break;
    case model::UiInputKind::Toggle:
        if (v.kind != model::WidgetKind::Checkbox) {
            return false;
        }
        value = value != 0 ? 1 : 0;
        if (v.checked == (value != 0)) {
            return false;
        }
        v.checked = value != 0;
        changed = true;
        break;
    case model::UiInputKind::Select:
        if (v.kind != model::WidgetKind::List || value < 0 ||
            static_cast<std::size_t>(value) >= v.items.size()) {
            return false;
        }
        changed = true; // picking the selected row again is a pick too
        v.selected = value;
        text = v.items[static_cast<std::size_t>(value)].text;
        break;
    case model::UiInputKind::Text:
        if (v.kind != model::WidgetKind::TextInput || v.text == typed ||
            !model::is_line_text(typed, static_cast<std::size_t>(std::max(v.max_length, 0)), model::kMaxWidgetText)) {
            return false;
        }
        value = 0;
        changed = true;
        v.text = std::string(typed);
        text = v.text;
        break;
    default:
        return false;
    }
    if (changed || touched) {
        touch();
    }
    out = WidgetInput{w.script, w.callback, w.object, id, w.user, value, player, std::move(text), changed};
    return true;
}

bool ScriptUiTable::wants_pause(PlayerId player) const {
    return std::any_of(widgets_.begin(), widgets_.end(), [&](const auto& e) {
        const ScriptWidget& w = e.second;
        return w.widget.parent == 0 && w.widget.pause && w.widget.visible &&
               (w.player == kNoPlayer || w.player == player);
    });
}

std::shared_ptr<const model::ScriptUiView> ScriptUiTable::view(PlayerId player) const {
    static const std::shared_ptr<const model::ScriptUiView> kEmpty = std::make_shared<model::ScriptUiView>();
    if (widgets_.empty() && keys_.empty()) {
        return kEmpty;
    }
    Cached& c = views_[player.value];
    if (c.revision != revision_) {
        auto made = std::make_shared<model::ScriptUiView>();
        for (const ScriptKeyBinding& k : keys_) {
            made->keys.push_back(k.shown);
        }
        for (const auto& [id, w] : widgets_) { // ids ascend, so parents come first
            if (w.player == kNoPlayer || w.player == player) {
                made->widgets.push_back(w.widget);
                model::Widget& v = made->widgets.back();
                if (v.kind == model::WidgetKind::Button && w.toggles != 0) {
                    const ScriptWidget* t = find(w.toggles);
                    v.checked = t && t->widget.visible; // drawn pressed while its panel is shown
                } else if (v.kind == model::WidgetKind::WorldLabel) {
                    v.checked = !w.callback.empty(); // clickable
                }
            }
        }
        add_documents(*made, player);
        c.revision = revision_;
        c.view = c.view && *c.view == *made ? c.view : std::shared_ptr<const model::ScriptUiView>(std::move(made));
    }
    return c.view;
}

std::optional<model::InterfaceParts> ScriptUiTable::parts(PlayerId player) const {
    const auto it = player_parts_.find(player.value);
    return it != player_parts_.end() ? it->second : parts_;
}

void ScriptUiTable::reset_parts(PlayerId player) {
    if (player == kNoPlayer) {
        parts_.reset();
        player_parts_.clear();
    } else {
        player_parts_[player.value].reset();
    }
}

// --- Commands ------------------------------------------------------------------------

bool Simulation::apply_script_ui(const CommandMessage& msg) {
    if (apply_key_bindings(msg) || apply_ui_documents(msg)) {
        return true;
    }
    const auto* create = msg.command.get_if<cmd::CreateWidget>();
    const auto* set = msg.command.get_if<cmd::SetWidget>();
    const auto* items = msg.command.get_if<cmd::SetWidgetItem>();
    const auto* destroy = msg.command.get_if<cmd::DestroyWidget>();
    const auto* input = msg.command.get_if<cmd::UiInput>();
    if (const auto* pause = msg.command.get_if<cmd::SetMenuPause>()) {
        if (msg.issuer == kSystemPlayer) {
            menu_pause_ = pause->paused;
        }
        return true;
    }
    if (const auto* parts = msg.command.get_if<cmd::SetInterface>()) {
        if (msg.issuer != kSystemPlayer) {
            events_.push_back(event::CommandRejected{msg.issuer, static_cast<std::uint16_t>(msg.command.index()),
                                                     "only the game may do this"});
        } else if (parts->player.value > kMaxPlayerId) {
            return true;
        } else if (parts->reset) {
            world_.script_ui().reset_parts(parts->player);
        } else {
            const bool has_part =
                parts->part >= 0 && parts->part < static_cast<std::int32_t>(model::InterfacePart::Count);
            if (has_part || parts->groups >= 0) {
                world_.script_ui().change_parts(parts->player, setup_.interface_parts, [&](model::InterfaceParts& p) {
                    if (has_part) {
                        p.show(static_cast<model::InterfacePart>(parts->part), parts->shown);
                    }
                    if (parts->groups >= 0) {
                        p.groups = static_cast<std::uint8_t>(std::min(parts->groups, std::int32_t{model::kMaxUnitGroups}));
                    }
                });
            }
        }
        return true;
    }
    if (!create && !set && !items && !destroy && !input) {
        return false;
    }
    ScriptUiTable& ui = world_.script_ui();
    if (input) {
        WidgetInput done;
        if (msg.issuer != kSystemPlayer &&
            ui.input(input->widget, static_cast<model::UiInputKind>(input->kind), input->value, msg.issuer, done,
                     input->text)) {
            pending_ui_.push_back(std::move(done));
        }
        return true;
    }
    if (msg.issuer != kSystemPlayer) {
        events_.push_back(event::CommandRejected{msg.issuer, static_cast<std::uint16_t>(msg.command.index()),
                                                 "only the game may do this"});
        return true;
    }
    if (create) {
        ScriptWidget w;
        w.script = create->script;
        w.callback = create->callback;
        w.user = create->user;
        w.player = create->player;
        w.object = create->owner;
        w.widget = create->widget;
        w.widget.items.clear();
        w.widget.selected = -1;
        w.widget.value = std::isfinite(w.widget.value) ? std::clamp(w.widget.value, 0.0f, 1.0f) : 0.0f;
        w.widget.x = std::clamp(w.widget.x, -model::kMaxWidgetSize, model::kMaxWidgetSize);
        w.widget.y = std::clamp(w.widget.y, -model::kMaxWidgetSize, model::kMaxWidgetSize);
        w.widget.width = std::clamp(w.widget.width, 0, model::kMaxWidgetSize);
        w.widget.height = std::clamp(w.widget.height, 0, model::kMaxWidgetSize);
        w.widget.rows = std::clamp(w.widget.rows, 1, 32);
        w.widget.max_length = std::clamp(w.widget.max_length, 0, model::kMaxTextInputLength);
        if (w.widget.kind == model::WidgetKind::TextInput &&
            !model::is_line_text(w.widget.text, static_cast<std::size_t>(w.widget.max_length),
                                 model::kMaxWidgetText)) {
            return true;
        }
        w.toggles = create->toggles;
        const auto finite = [](float f) { return std::isfinite(f) ? std::clamp(f, -1e7f, 1e7f) : 0.0f; };
        w.widget.at_x = finite(w.widget.at_x);
        w.widget.at_y = finite(w.widget.at_y);
        w.widget.at_z = finite(w.widget.at_z);
        if ((w.widget.kind == model::WidgetKind::WorldLabel || w.widget.kind == model::WidgetKind::MapMarker) &&
            w.widget.target != 0) {
            w.object = ObjectId{w.widget.target}; // hangs on it, dies with it
            if (!world_.exists(w.object)) {
                return true;
            }
        }
        if (w.toggles != 0) {
            const ScriptWidget* t = ui.find(w.toggles);
            if (!t || t->widget.kind != model::WidgetKind::Panel) {
                return true; // a tab of nothing
            }
        }
        if ((!w.object || world_.exists(w.object)) && ui.check(w, create->parent) == WidgetStatus::Ok) {
            ui.add(std::move(w), create->parent);
        }
        return true;
    }
    if (destroy) {
        if (destroy->script != 0) {
            ui.destroy_script(destroy->script);
        } else {
            ui.destroy(destroy->widget);
        }
        return true;
    }
    if (set) {
        ui.edit(set->widget, [&](model::Widget& w) {
            const std::int32_t i = set->number;
            const std::int32_t size = std::clamp(i, 0, model::kMaxWidgetSize);
            switch (static_cast<model::WidgetProperty>(set->property)) {
            case model::WidgetProperty::Text:
                if (w.kind == model::WidgetKind::TextInput &&
                    !model::is_line_text(set->text, static_cast<std::size_t>(std::max(w.max_length, 0)),
                                         model::kMaxWidgetText)) {
                    return false;
                }
                w.text = cut(set->text, model::kMaxWidgetText);
                return true;
            case model::WidgetProperty::Tooltip:
                w.tooltip = cut(set->text, model::kMaxWidgetTooltip);
                return true;
            case model::WidgetProperty::Icon:
                w.icon = cut(set->text, model::kMaxWidgetPath);
                return true;
            case model::WidgetProperty::Value:
                if (!std::isfinite(set->value)) {
                    return false;
                }
                w.value = std::clamp(set->value, 0.0f, 1.0f);
                return true;
            case model::WidgetProperty::Checked:
                w.checked = i != 0;
                return true;
            case model::WidgetProperty::Enabled:
                w.enabled = i != 0;
                return true;
            case model::WidgetProperty::Visible:
                w.visible = i != 0;
                return true;
            case model::WidgetProperty::Selected:
                w.selected = i >= 0 && static_cast<std::size_t>(i) < w.items.size() ? i : -1;
                return true;
            case model::WidgetProperty::OffsetX:
                w.x = std::clamp(i, -model::kMaxWidgetSize, model::kMaxWidgetSize);
                return true;
            case model::WidgetProperty::OffsetY:
                w.y = std::clamp(i, -model::kMaxWidgetSize, model::kMaxWidgetSize);
                return true;
            case model::WidgetProperty::Width:
                w.width = size;
                return true;
            case model::WidgetProperty::Height:
                w.height = size;
                return true;
            case model::WidgetProperty::Pause:
                if (w.kind != model::WidgetKind::Panel) {
                    return false;
                }
                w.pause = i != 0;
                return true;
            case model::WidgetProperty::Color:
                if (w.kind != model::WidgetKind::Label && w.kind != model::WidgetKind::Progress &&
                    w.kind != model::WidgetKind::MapMarker) {
                    return false;
                }
                w.color = static_cast<std::uint32_t>(i) | 0xff000000u;
                return true;
            case model::WidgetProperty::PositionX:
            case model::WidgetProperty::PositionY:
            case model::WidgetProperty::PositionZ: {
                if (w.kind != model::WidgetKind::MapMarker || w.target != 0 || !std::isfinite(set->value)) {
                    return false;
                }
                const auto axis = static_cast<model::WidgetProperty>(set->property);
                float& at = axis == model::WidgetProperty::PositionX   ? w.at_x
                            : axis == model::WidgetProperty::PositionY ? w.at_y
                                                                       : w.at_z;
                at = std::clamp(set->value, -1e7f, 1e7f);
                return true;
            }
            }
            return false;
        });
        return true;
    }
    ui.edit(items->widget, [&](model::Widget& w) {
        if (w.kind != model::WidgetKind::List && w.kind != model::WidgetKind::Dialog) {
            return false;
        }
        const auto n = static_cast<std::int32_t>(w.items.size());
        const std::int32_t at = items->index;
        model::WidgetItem item{cut(items->text, model::kMaxWidgetText),
                               cut(items->tooltip, model::kMaxWidgetTooltip), items->user};
        switch (static_cast<model::WidgetItemOp>(items->op)) {
        case model::WidgetItemOp::Add:
            if (w.items.size() >= (w.kind == model::WidgetKind::Dialog ? model::kMaxDialogItems
                                                                       : model::kMaxListItems)) {
                return false;
            }
            w.items.push_back(std::move(item));
            return true;
        case model::WidgetItemOp::Set:
            if (at < 0 || at >= n) {
                return false;
            }
            if (w.kind == model::WidgetKind::Dialog) {
                w.items[static_cast<std::size_t>(at)] = std::move(item);
                return true;
            }
            w.items[static_cast<std::size_t>(at)].text = std::move(item.text);
            return true;
        case model::WidgetItemOp::Remove:
            if (at < 0 || at >= n) {
                return false;
            }
            w.items.erase(w.items.begin() + at);
            w.selected = w.selected == at ? -1 : w.selected > at ? w.selected - 1 : w.selected;
            return true;
        case model::WidgetItemOp::Clear:
            w.items.clear();
            w.selected = -1;
            return true;
        }
        return false;
    });
    return true;
}

// Callbacks and events of the clicks applied in this tick, after the commands, also while
// the game is paused.
void Simulation::run_ui_inputs() {
    world_.script_ui().count_tick();
    world_.script_ui().expire_notes(static_cast<std::uint32_t>(std::max(1L, std::lround(1.0f / dt()))));
    if (pending_ui_.empty()) {
        return;
    }
    const std::vector<WidgetInput> inputs = std::move(pending_ui_);
    pending_ui_.clear();
    for (const WidgetInput& in : inputs) {
        if (!in.action.empty()) {
            run_key_action(in);
            continue;
        }
        if (in.request != 0) { // a page's action: no event, one answer
            if (world_.script_ui().find(in.widget)) {
                world_.script_ui().begin_action(in);
                if (ui_handler_) {
                    ui_handler_(in);
                }
                world_.script_ui().end_action();
            }
            continue;
        }
        ScriptEvent ev{in.changed ? "UIChanged" : "UIClicked",
                       in.object,
                       {},
                       static_cast<std::int32_t>(in.widget),
                       in.value,
                       0.0f,
                       in.text,
                       0};
        ev.player = in.player;
        world_.events().raise(std::move(ev));
        if (ui_handler_ && !in.callback.empty() && world_.script_ui().find(in.widget)) {
            ui_handler_(in);
        }
    }
}

} // namespace oe::sim

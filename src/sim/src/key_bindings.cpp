// Keys scripts bind to actions (`namespace OEInput`): the table's part and its commands. The
// bindings are part of the World's ScriptUiTable. Clients send bound actions (cmd::KeyPress)
// and changes to their own held modifiers and pointer buttons (cmd::SetHeldInput).
#include "oe/model/text_input.hpp"
#include "oe/sim/simulation.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace oe::sim {

const char* key_bind_status_text(KeyBindStatus status) {
    switch (status) {
    case KeyBindStatus::Ok: return "ok";
    case KeyBindStatus::BadAction: return "the action needs a short name";
    case KeyBindStatus::BadLabel: return "the label is too long";
    case KeyBindStatus::BadKey: return "that is not a key";
    case KeyBindStatus::Reserved: return "the game uses that key";
    case KeyBindStatus::KeyTaken: return "another action has that key";
    case KeyBindStatus::TooMany: return "too many key bindings";
    case KeyBindStatus::TooLong: return "the callback name is too long";
    }
    return "unknown";
}

const ScriptKeyBinding* ScriptUiTable::find_key(std::string_view action) const {
    const auto it = std::find_if(keys_.begin(), keys_.end(),
                                 [&](const ScriptKeyBinding& k) { return k.shown.action == action; });
    return it != keys_.end() ? &*it : nullptr;
}

KeyBindStatus ScriptUiTable::check_binding(std::string_view action, std::string_view key, std::string_view label,
                                           std::string_view callback) const {
    if (action.empty() || !model::is_line_text(action, model::kMaxKeyActionLength, model::kMaxKeyActionLength)) {
        return KeyBindStatus::BadAction;
    }
    if (!model::is_line_text(label, model::kMaxKeyLabelLength, model::kMaxKeyLabelLength * 4)) {
        return KeyBindStatus::BadLabel;
    }
    if (callback.size() > kMaxWidgetCallbackLength) {
        return KeyBindStatus::TooLong;
    }
    const auto chord = model::parse_key_chord(key);
    if (!chord) {
        return KeyBindStatus::BadKey;
    }
    if (model::key_chord_reserved(*chord)) {
        return KeyBindStatus::Reserved;
    }
    const std::string canonical = model::key_chord_text(*chord);
    for (const ScriptKeyBinding& k : keys_) {
        if (k.shown.key == canonical && k.shown.action != action) {
            return KeyBindStatus::KeyTaken;
        }
    }
    if (keys_.size() >= model::kMaxKeyBindings && !find_key(action)) {
        return KeyBindStatus::TooMany;
    }
    return KeyBindStatus::Ok;
}

bool ScriptUiTable::bind(std::uint32_t script, std::string_view action, std::string_view key,
                         std::string_view label, std::string_view callback) {
    if (check_binding(action, key, label, callback) != KeyBindStatus::Ok) {
        return false;
    }
    ScriptKeyBinding made{{std::string(action), model::key_chord_text(*model::parse_key_chord(key)),
                           std::string(label)},
                          script,
                          std::string(callback)};
    const auto it = std::find_if(keys_.begin(), keys_.end(),
                                 [&](const ScriptKeyBinding& k) { return k.shown.action == action; });
    if (it != keys_.end()) {
        *it = std::move(made);
    } else {
        keys_.push_back(std::move(made));
    }
    touch();
    return true;
}

bool ScriptUiTable::unbind(std::string_view action) {
    if (std::erase_if(keys_, [&](const ScriptKeyBinding& k) { return k.shown.action == action; }) == 0) {
        return false;
    }
    touch();
    return true;
}

bool ScriptUiTable::press(std::string_view action, PlayerId player, std::uint32_t window, WidgetInput& out) {
    const ScriptKeyBinding* k = find_key(action);
    if (!k || player == kNoPlayer) {
        return false;
    }
    Presses& p = presses_[player.value];
    if (p.count == 0 || ticks_ - p.since >= window) {
        p = {ticks_, 0};
    }
    if (p.count >= kKeyPressesPerWindow) {
        return false;
    }
    ++p.count;
    out = WidgetInput{};
    out.script = k->script;
    out.callback = k->callback;
    out.player = player;
    out.action = k->shown.action;
    return true;
}

bool Simulation::apply_key_bindings(const CommandMessage& msg) {
    if (const auto* held = msg.command.get_if<cmd::SetHeldInput>()) {
        if (msg.issuer != kNoPlayer && msg.issuer.value <= kMaxPlayerId) {
            edit_view(msg.issuer).held_input = held->bits;
        }
        return true;
    }
    const auto* bind = msg.command.get_if<cmd::BindKey>();
    const auto* unbind = msg.command.get_if<cmd::UnbindKey>();
    const auto* press = msg.command.get_if<cmd::KeyPress>();
    if (!bind && !unbind && !press) {
        return false;
    }
    ScriptUiTable& ui = world_.script_ui();
    if (press) {
        WidgetInput done;
        const auto window = static_cast<std::uint32_t>(std::max(1L, std::lround(1.0f / dt()))); // a second
        if (msg.issuer != kSystemPlayer && ui.press(press->action, msg.issuer, window, done)) {
            pending_ui_.push_back(std::move(done));
        }
        return true;
    }
    if (msg.issuer != kSystemPlayer) {
        events_.push_back(event::CommandRejected{msg.issuer, static_cast<std::uint16_t>(msg.command.index()),
                                                 "only the game may do this"});
        return true;
    }
    if (bind) {
        ui.bind(bind->script, bind->action, bind->key, bind->label, bind->callback);
    } else {
        ui.unbind(unbind->action);
    }
    return true;
}

// KeyAction (GetText: the action, GetInt: the player), then the binding's callback.
void Simulation::run_key_action(const WidgetInput& in) {
    ScriptEvent ev{"KeyAction", {}, {}, static_cast<std::int32_t>(in.player.value), 0, 0.0f, in.action, 0};
    ev.player = in.player;
    world_.events().raise(std::move(ev));
    if (ui_handler_ && !in.callback.empty() && world_.script_ui().find_key(in.action)) {
        ui_handler_(in);
    }
}

} // namespace oe::sim

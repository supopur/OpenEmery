// HTML documents of mods (`OEUI::Document`, docs/modding/html-ui.md): their rows, notes and actions.
// Part of the World's ScriptUiTable. The page itself runs on the client; here is only what the
// scripts tell it and what a player asks through it.
#include "oe/sim/simulation.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace oe::sim {

namespace {

constexpr std::uint32_t kNoteSeconds = 5;

bool usable_field(const model::UiField& f) {
    return model::is_ui_name(f.name) && f.text.size() <= model::kMaxUiText && std::isfinite(f.number);
}

} // namespace

bool ScriptUiTable::is_document(std::uint32_t id) const {
    const ScriptWidget* w = find(id);
    return w && w->widget.kind == model::WidgetKind::Document;
}

const model::UiRow* ScriptUiTable::find_row(std::uint32_t document, std::string_view table, std::int32_t row) const {
    const auto d = documents_.find(document);
    if (d == documents_.end()) {
        return nullptr;
    }
    const auto r = d->second.rows.find(std::pair(std::string(table), row));
    return r != d->second.rows.end() ? &r->second : nullptr;
}

bool ScriptUiTable::set_field(std::uint32_t document, const std::string& table, std::int32_t row,
                              const model::UiField& field) {
    if (!is_document(document) || (!table.empty() && !model::is_ui_name(table)) || !usable_field(field)) {
        return false;
    }
    Document& d = documents_[document];
    const auto key = std::pair(table, row);
    auto it = d.rows.find(key);
    if (it == d.rows.end()) {
        if (d.rows.size() >= model::kMaxUiRows) {
            return false;
        }
        it = d.rows.emplace(key, model::UiRow{next_row_++, document, table, row, {}}).first;
    }
    auto& fields = it->second.fields;
    const auto f = std::find_if(fields.begin(), fields.end(), [&](const auto& x) { return x.name == field.name; });
    if (f == fields.end()) {
        if (fields.size() >= model::kMaxUiFields) {
            return false;
        }
        fields.push_back(field);
    } else if (*f == field) {
        return true; // scripts write the same value again and again
    } else {
        *f = field;
    }
    touch();
    return true;
}

void ScriptUiTable::remove_rows(std::uint32_t document, const std::string& table, std::int32_t row, bool all) {
    const auto d = documents_.find(document);
    if (d == documents_.end()) {
        return;
    }
    const std::size_t gone = std::erase_if(d->second.rows, [&](const auto& r) {
        return r.first.first == table && (all || r.first.second == row);
    });
    if (gone > 0) {
        touch();
    }
}

bool ScriptUiTable::set_action(std::uint32_t document, const std::string& name, const std::string& callback) {
    if (!is_document(document) || !model::is_ui_name(name) || callback.size() > kMaxWidgetCallbackLength) {
        return false;
    }
    auto& actions = documents_[document].actions;
    if (callback.empty()) {
        return actions.erase(name) > 0;
    }
    if (!actions.contains(name) && actions.size() >= model::kMaxUiActions) {
        return false;
    }
    actions[name] = callback;
    return true;
}

bool ScriptUiTable::add_note(model::UiNote note, PlayerId player) {
    if (!is_document(note.document) || note.text.size() > model::kMaxUiText ||
        (note.request == 0 && !model::is_ui_name(note.name))) {
        return false;
    }
    if (note.request != 0 && action_ && action_->request == note.request && action_->player == player &&
        action_->widget == note.document) {
        if (action_answered_) {
            return false; // the first answer counts
        }
        action_answered_ = true;
    }
    if (notes_.size() >= model::kMaxUiNotes) {
        notes_.erase(notes_.begin());
    }
    note.id = next_note_++;
    notes_.push_back({std::move(note), player, ticks_});
    touch();
    return true;
}

void ScriptUiTable::expire_notes(std::uint32_t ticks_per_second) {
    const std::uint64_t keep = std::uint64_t{kNoteSeconds} * ticks_per_second;
    if (std::erase_if(notes_, [&](const KeptNote& n) { return ticks_ - n.tick > keep; }) > 0) {
        touch();
    }
}

bool ScriptUiTable::act(const cmd::UiAction& c, PlayerId player, std::uint32_t window, WidgetInput& out) {
    if (player == kNoPlayer || c.request == 0 || !is_document(c.document) || !usable(c.document, player)) {
        return false;
    }
    Presses& p = action_presses_[player.value];
    if (p.count == 0 || ticks_ - p.since >= window) {
        p = {ticks_, 0};
    }
    if (p.count >= kUiActionsPerWindow) {
        return false; // the page's promise times out
    }
    ++p.count;
    const auto refuse = [&](const char* why) {
        add_note({0, c.document, c.request, false, {}, why, 0}, player);
        return false;
    };
    const auto d = documents_.find(c.document);
    const auto a = d != documents_.end() ? d->second.actions.find(c.name) : std::map<std::string, std::string>::iterator{};
    if (d == documents_.end() || a == d->second.actions.end()) {
        return refuse("unknown action");
    }
    if (c.arguments.size() > model::kMaxUiArguments ||
        !std::all_of(c.arguments.begin(), c.arguments.end(), usable_field)) {
        return refuse("bad arguments");
    }
    const ScriptWidget& w = *find(c.document);
    out = WidgetInput{};
    out.script = w.script;
    out.callback = a->second;
    out.object = w.object;
    out.widget = c.document;
    out.player = player;
    out.request = c.request;
    out.arguments = c.arguments;
    return true;
}

void ScriptUiTable::begin_action(const WidgetInput& input) {
    action_ = input;
    action_answered_ = false;
}

void ScriptUiTable::end_action() {
    if (action_ && !action_answered_) { // a callback that says nothing has accepted
        const WidgetInput done = *action_;
        add_note({0, done.widget, done.request, true, {}, {}, 0}, done.player);
    }
    action_.reset();
}

void ScriptUiTable::add_documents(model::ScriptUiView& view, PlayerId player) const {
    for (const model::Widget& w : view.widgets) {
        const auto d = w.kind == model::WidgetKind::Document ? documents_.find(w.id) : documents_.end();
        if (d == documents_.end()) {
            continue;
        }
        for (const auto& [key, row] : d->second.rows) {
            view.rows.push_back(row);
        }
    }
    std::sort(view.rows.begin(), view.rows.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
    for (const KeptNote& n : notes_) {
        const ScriptWidget* w = find(n.note.document);
        if (w && (w->player == kNoPlayer || w->player == player) && (n.player == kNoPlayer || n.player == player)) {
            view.notes.push_back(n.note);
        }
    }
}

void ScriptUiTable::forget_document(std::uint32_t id) {
    documents_.erase(id);
    std::erase_if(notes_, [&](const KeptNote& n) { return n.note.document == id; });
}

bool Simulation::apply_ui_documents(const CommandMessage& msg) {
    ScriptUiTable& ui = world_.script_ui();
    if (const auto* act = msg.command.get_if<cmd::UiAction>()) {
        WidgetInput done;
        const auto window = static_cast<std::uint32_t>(std::max(1L, std::lround(1.0f / dt()))); // a second
        if (msg.issuer != kSystemPlayer && ui.act(*act, msg.issuer, window, done)) {
            pending_ui_.push_back(std::move(done));
        }
        return true;
    }
    const auto* field = msg.command.get_if<cmd::SetUiField>();
    const auto* remove = msg.command.get_if<cmd::RemoveUiRows>();
    const auto* action = msg.command.get_if<cmd::SetUiAction>();
    const auto* note = msg.command.get_if<cmd::SendUiNote>();
    if (!field && !remove && !action && !note) {
        return false;
    }
    if (msg.issuer != kSystemPlayer) {
        events_.push_back(event::CommandRejected{msg.issuer, static_cast<std::uint16_t>(msg.command.index()),
                                                 "only the game may do this"});
    } else if (field) {
        ui.set_field(field->document, field->table, field->row, field->field);
    } else if (remove) {
        ui.remove_rows(remove->document, remove->table, remove->row, remove->all);
    } else if (action) {
        ui.set_action(action->document, action->name, action->callback);
    } else {
        ui.add_note({0, note->document, note->request, note->ok, note->name, note->text, note->value}, note->player);
    }
    return true;
}

} // namespace oe::sim

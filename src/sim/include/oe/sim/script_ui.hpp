#pragma once
// The interface elements scripts make (`namespace OEUI`, docs/modding/openemery-api.md;
// ownership and limits: docs/sim.md "Script interface"). Part of the World: written only by
// commands (cmd::CreateWidget, SetWidget, SetWidgetItems, DestroyWidget, UiInput) and read by
// views (model::ScriptUiView, one for each player).

#include "oe/model/interface.hpp"
#include "oe/model/script_ui.hpp"
#include "oe/sim/ids.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace oe::sim {

namespace cmd {
struct UiAction;
}

// Limits. An element or row beyond one is refused.
inline constexpr std::size_t kMaxWidgets = 4096;         // in a world
inline constexpr std::size_t kMaxWidgetsPerPlayer = 256; // of one player, or of "everybody"
inline constexpr std::size_t kMaxPanelsPerPlayer = 32;
inline constexpr std::size_t kMaxDocumentsPerPlayer = 8;
inline constexpr std::size_t kMaxWidgetCallbackLength = 128;

enum class WidgetStatus : std::uint8_t {
    Ok,
    BadKind,
    BadParent,  // none, or not a panel, row or column
    TooDeep,    // model::kMaxWidgetDepth
    TooLong,    // a text, tooltip, path or callback name over its limit
    NoObject,   // the owner object is not an object
    BadPlayer,
    TooMany,    // kMaxWidgets
    TooManyOfPlayer,
    TooManyPanels,
};
const char* widget_status_text(WidgetStatus status);

// An element as the sim keeps it: what views see, and whose it is.
struct ScriptWidget {
    model::Widget widget;
    PlayerId player;          // none: everybody (inherited from the panel)
    ObjectId object;          // none, or the object the panel dies with (inherited)
    std::uint32_t script = 0; // who made it, and whose callback
    std::string callback;
    std::int32_t user = 0;
    std::uint32_t toggles = 0;           // a button: the panel it shows and hides
    std::vector<std::uint32_t> children; // in creation order
};

// What a player's click did to an element.
struct WidgetInput {
    std::uint32_t script = 0;
    std::string callback;
    ObjectId object;
    std::uint32_t widget = 0;
    std::int32_t user = 0;
    std::int32_t value = 0; // the selected row, or a checkbox's new state
    PlayerId player;
    std::string text; // the element's (a list: the row's) text
    bool changed = false; // a list, checkbox or text field changed (else a button click)
    std::string action{}; // not empty: a bound key was pressed (OEInput); no element
    std::uint32_t request = 0; // not 0: an action of a document (ui_documents.cpp), to be answered
    std::vector<model::UiField> arguments{};
};

enum class KeyBindStatus : std::uint8_t {
    Ok,
    BadAction,  // empty, too long or with control characters
    BadLabel,
    BadKey,     // not a key name
    Reserved,   // the engine uses it
    KeyTaken,   // by another action
    TooMany,    // model::kMaxKeyBindings
    TooLong,    // the callback's name
};
const char* key_bind_status_text(KeyBindStatus status);

// One binding as the sim keeps it.
struct ScriptKeyBinding {
    model::KeyBinding shown;
    std::uint32_t script = 0; // who bound it, and whose callback
    std::string callback;
};

// The most presses of bound keys a player's client is heard for in one window of ticks.
inline constexpr std::uint32_t kKeyPressesPerWindow = 10;
// The same for actions of documents.
inline constexpr std::uint32_t kUiActionsPerWindow = 30;

class ScriptUiTable {
  public:
    // The id the next add() returns.
    std::uint32_t next_id() const { return next_id_; }
    WidgetStatus check(const ScriptWidget& w, std::uint32_t parent) const;
    // The caller check()ed. `w.widget.id`, parent, player and object are set here.
    std::uint32_t add(ScriptWidget w, std::uint32_t parent);
    // The element and everything below it.
    bool destroy(std::uint32_t id);
    // Every element of a script, of a deleted object or of a player given up.
    std::size_t destroy_script(std::uint32_t script);
    std::size_t destroy_object(ObjectId object);
    std::size_t destroy_player(PlayerId player);

    const ScriptWidget* find(std::uint32_t id) const;
    std::size_t size() const { return widgets_.size(); }
    std::size_t size(PlayerId player) const;

    // Changes a copy of an element with `change`; if it differs it replaces the element and
    // views are rebuilt. `change` returns false to leave it as it was.
    template <class Change> bool edit(std::uint32_t id, Change change) {
        const auto it = widgets_.find(id);
        if (it == widgets_.end()) {
            return false;
        }
        model::Widget copy = it->second.widget;
        if (!change(copy) || copy == it->second.widget) {
            return false;
        }
        it->second.widget = std::move(copy);
        touch();
        return true;
    }

    // Whether `player` sees the element and it, and every element around it, is visible and
    // (for input) enabled.
    bool usable(std::uint32_t id, PlayerId player) const;
    // A player's click, tick, row or typed line: checks it, changes the element and says what
    // happened. False if it was not allowed or changed nothing.
    bool input(std::uint32_t id, model::UiInputKind kind, std::int32_t value, PlayerId player, WidgetInput& out,
               std::string_view typed = {});

    // Keys bound to actions (OEInput, key_bindings.cpp). Binding an action again replaces it.
    KeyBindStatus check_binding(std::string_view action, std::string_view key, std::string_view label,
                                std::string_view callback) const;
    bool bind(std::uint32_t script, std::string_view action, std::string_view key, std::string_view label,
              std::string_view callback);
    bool unbind(std::string_view action);
    const ScriptKeyBinding* find_key(std::string_view action) const;
    // A player pressed the key of `action`: false if it is not bound or the player presses too
    // often (more than kKeyPressesPerWindow in `window` ticks).
    bool press(std::string_view action, PlayerId player, std::uint32_t window, WidgetInput& out);
    void count_tick() { ++ticks_; } // every tick, paused or not

    // Documents (ui_documents.cpp): the values and rows scripts write, what is said to the page,
    // and the actions players send through it.
    bool is_document(std::uint32_t id) const;
    const model::UiRow* find_row(std::uint32_t document, std::string_view table, std::int32_t row) const;
    bool set_field(std::uint32_t document, const std::string& table, std::int32_t row, const model::UiField& field);
    void remove_rows(std::uint32_t document, const std::string& table, std::int32_t row, bool all);
    bool set_action(std::uint32_t document, const std::string& name, const std::string& callback); // empty: none
    bool add_note(model::UiNote note, PlayerId player); // no player: everybody who sees the document
    void expire_notes(std::uint32_t ticks_per_second);
    // Checks a player's action; false if it is not to be run (the page may have been told why).
    bool act(const cmd::UiAction& action, PlayerId player, std::uint32_t window, WidgetInput& out);
    // The action whose callback runs now, or null. end_action() accepts it if the script did not answer.
    void begin_action(const WidgetInput& input);
    void end_action();
    const WidgetInput* action() const { return action_ ? &*action_ : nullptr; }

    // Whether a visible panel `player` sees asks for the game to stand still.
    bool wants_pause(PlayerId player) const;

    // The parts of the new interface scripts set for `player` (OEUI::ShowPart; no player:
    // everybody's), or nothing while the mods' own count.
    std::optional<model::InterfaceParts> parts(PlayerId player) const;
    // Changes the parts of `player`, or of everybody, with `change`, starting from `base` (the
    // mods' own) where no script has set them.
    template <class Change> void change_parts(PlayerId player, const model::InterfaceParts& base, Change change) {
        const auto apply = [&](std::optional<model::InterfaceParts>& p) {
            if (!p) {
                p = base;
            }
            change(*p);
        };
        if (player == kNoPlayer) {
            apply(parts_);
            for (auto& [number, own] : player_parts_) {
                apply(own);
            }
        } else {
            auto [it, added] = player_parts_.try_emplace(player.value, parts_);
            apply(it->second);
        }
    }
    void reset_parts(PlayerId player);

    // What `player` sees: the same pointer while nothing changed.
    std::shared_ptr<const model::ScriptUiView> view(PlayerId player) const;

  private:
    using Widgets = std::map<std::uint32_t, ScriptWidget>;
    void touch() { ++revision_; } // views are rebuilt on the next request: elements change seldom
    void erase_tree(std::uint32_t id);
    void add_documents(model::ScriptUiView& view, PlayerId player) const;
    void forget_document(std::uint32_t id);

    Widgets widgets_;
    std::unordered_map<std::uint32_t, std::size_t> per_player_; // by owner (0: everybody)
    std::unordered_map<std::uint32_t, std::size_t> panels_;
    std::uint32_t next_id_ = 1;
    std::uint64_t revision_ = 1;
    struct Cached {
        std::uint64_t revision = 0;
        std::shared_ptr<const model::ScriptUiView> view;
    };
    mutable std::unordered_map<std::uint32_t, Cached> views_;
    std::vector<ScriptKeyBinding> keys_; // in the order they were bound
    struct Presses {
        std::uint64_t since = 0;
        std::uint32_t count = 0;
    };
    std::unordered_map<std::uint32_t, Presses> presses_; // by player
    std::uint64_t ticks_ = 0;
    struct Document {
        std::map<std::pair<std::string, std::int32_t>, model::UiRow> rows; // by table and row
        std::map<std::string, std::string> actions;                        // name: callback
    };
    struct KeptNote {
        model::UiNote note;
        PlayerId player;
        std::uint64_t tick = 0;
    };
    std::map<std::uint32_t, Document> documents_;
    std::unordered_map<std::uint32_t, std::size_t> document_count_; // by owner
    std::vector<KeptNote> notes_;
    std::unordered_map<std::uint32_t, Presses> action_presses_; // by player
    std::optional<WidgetInput> action_;
    bool action_answered_ = false;
    std::uint32_t next_row_ = 1, next_note_ = 1;
    std::optional<model::InterfaceParts> parts_; // everybody's
    // Players with their own; an empty entry: reset to the mods' own.
    std::unordered_map<std::uint32_t, std::optional<model::InterfaceParts>> player_parts_;
};

} // namespace oe::sim

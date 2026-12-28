#pragma once
// The interface elements scripts make (`namespace OEUI`, docs/modding/openemery-api.md;
// ownership and limits: docs/sim.md "Script interface"). Part of the World: written only by
// commands (cmd::CreateWidget, SetWidget, SetWidgetItems, DestroyWidget, UiInput) and read by
// views (model::ScriptUiView, one for each player).

#include "oe/model/script_ui.hpp"
#include "oe/sim/ids.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace oe::sim {

// Limits. An element or row beyond one is refused.
inline constexpr std::size_t kMaxWidgets = 4096;         // in a world
inline constexpr std::size_t kMaxWidgetsPerPlayer = 256; // of one player, or of "everybody"
inline constexpr std::size_t kMaxPanelsPerPlayer = 32;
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

    // Whether a visible panel `player` sees asks for the game to stand still.
    bool wants_pause(PlayerId player) const;

    // What `player` sees: the same pointer while nothing changed.
    std::shared_ptr<const model::ScriptUiView> view(PlayerId player) const;

  private:
    using Widgets = std::map<std::uint32_t, ScriptWidget>;
    void touch() { ++revision_; } // views are rebuilt on the next request: elements change seldom
    void erase_tree(std::uint32_t id);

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
};

} // namespace oe::sim

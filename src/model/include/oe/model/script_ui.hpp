#pragma once
// Interface elements that scripts make (`namespace OEUI`, docs/modding/openemery-api.md):
// what one element is, with no layout and no drawing. The sim keeps them, the protocol
// carries them and the ui module lays them out and draws them.
//
// Lengths are pixels of the original's 1024 x 768 layout (model/ui.hpp).

#include "oe/model/key_binding.hpp"
#include "oe/model/ui_document.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace oe::model {

enum class WidgetKind : std::uint8_t {
    Panel,    // a window: the root of a tree
    Row,      // children side by side
    Column,   // children below each other
    Label,
    Button,   // `text`, or `icon` (a command icon)
    List,     // selectable rows
    Progress, // a bar, `value` 0..1
    Image,    // `icon` is a picture path
    Checkbox,
    WorldLabel, // text and a picture above an object or a point of the world; a root, like a panel
    // A mod's own dialog file (legacy GameDialog); a root. `icon` is its path, each item an
    // element scripts changed: text the element's id, tooltip its new text, user kDialog* bits.
    Dialog,
    TextInput,  // one line the player types into; `text` is what was committed last
    MapMarker,  // a symbol on the minimap, on an object or a point; a root. `icon` is a picture path
    Document,   // a mod's HTML page (ui_document.hpp); a root. `icon` is its path
};
inline constexpr std::uint8_t kWidgetKindCount = 14;

// WidgetItem::user of a Dialog. An element id of "" is the whole dialog.
inline constexpr std::int32_t kDialogHidden = 1;
inline constexpr std::int32_t kDialogHasText = 2;
inline constexpr std::int32_t kDialogChecked = 4;

// Where a panel sits: a corner, an edge or the middle of the screen.
enum class UiAnchor : std::uint8_t {
    TopLeft,
    Top,
    TopRight,
    Left,
    Center,
    Right,
    BottomLeft,
    Bottom,
    BottomRight,
    Fullscreen,  // a full-screen menu: dims the game, takes all input, closes with its X or Escape
    CommandBar,  // a strip of the HUD above the command bar: the elements side by side
    InfoBar,     // a strip above the info panel (the selected unit)
};
inline constexpr std::uint8_t kUiAnchorCount = 12;

// Limits of the elements (sim::ScriptUiTable refuses what is past them, and the protocol
// reader too).
inline constexpr std::size_t kMaxWidgetText = 256;
inline constexpr std::size_t kMaxWidgetTooltip = 512;
inline constexpr std::size_t kMaxWidgetPath = 256;
inline constexpr std::size_t kMaxListItems = 128;
inline constexpr std::size_t kMaxDialogItems = 512; // overrides across a whole dialog, including nested panels
inline constexpr std::size_t kMaxWidgetDepth = 8; // the panel is depth 1
inline constexpr int kMaxWidgetSize = 2048;       // width, height and offsets
inline constexpr int kMaxTextInputLength = 128;   // characters; also at most kMaxWidgetText bytes

// The property cmd::SetWidget changes.
enum class WidgetProperty : std::uint8_t {
    Text,
    Tooltip,
    Icon,
    Value,
    Checked,
    Enabled,
    Visible,
    Selected,
    OffsetX,
    OffsetY,
    Width,
    Height,
    Pause, // a panel: the game stands still while it is shown (single-player only)
    Color, // labels, progress bars, map markers: `number` is the packed RGBA
    PositionX, // map markers on a point
    PositionY,
    PositionZ,
};
inline constexpr std::uint8_t kWidgetPropertyCount = 17;

// What cmd::SetWidgetItem does to a list's rows.
enum class WidgetItemOp : std::uint8_t { Add, Set, Remove, Clear };
inline constexpr std::uint8_t kWidgetItemOpCount = 4;

// What a player did (cmd::UiInput): pressed a button, ticked a checkbox (value 0 or 1),
// picked a row of a list (value: its index), committed a text field (the command's text).
enum class UiInputKind : std::uint8_t { Click, Toggle, Select, Text };
inline constexpr std::uint8_t kUiInputKindCount = 4;

struct WidgetItem {
    std::string text;
    std::string tooltip;
    std::int32_t user = 0;
    bool operator==(const WidgetItem&) const = default;
};

struct Widget {
    std::uint32_t id = 0;
    std::uint32_t parent = 0; // 0: a panel
    WidgetKind kind = WidgetKind::Label;
    UiAnchor anchor = UiAnchor::TopLeft; // panels
    std::int32_t x = 0, y = 0;           // panels: from the anchor toward the middle
    std::int32_t width = 0, height = 0;  // 0: from the content
    std::int32_t rows = 6;               // lists: rows shown
    bool visible = true;
    bool enabled = true;
    bool checked = false;       // checkboxes; a tab: its panel is shown; a world label: it is clickable
    float value = 0.0f;         // progress bars, 0..1
    std::int32_t selected = -1; // lists
    std::string text;           // label, button, checkbox; panels: the title
    std::string tooltip;
    std::string icon; // buttons: a command icon name; images: a picture path
    std::vector<WidgetItem> items;
    bool pause = false;           // panels: see WidgetProperty::Pause
    std::uint32_t target = 0;     // world labels: the object it hangs on (0: the point below)
    float at_x = 0, at_y = 0, at_z = 0; // world labels, map markers: the point, or an offset from the object
    std::int32_t max_length = 0; // text fields: the most characters
    std::uint32_t color = 0;     // packed RGBA (model::UiColor::packed); 0: the usual one
    bool operator==(const Widget&) const = default;
};

// What one player sees: its own panels and everybody's, sorted by id (so parents come
// before their children, and children in creation order).
struct ScriptUiView {
    std::vector<Widget> widgets;
    std::vector<KeyBinding> keys; // OEInput, the same for every player
    std::vector<UiRow> rows;      // of the documents in `widgets`, by id
    std::vector<UiNote> notes;    // to those documents, by id; each is kept a few seconds
    bool operator==(const ScriptUiView&) const = default;
};

} // namespace oe::model
